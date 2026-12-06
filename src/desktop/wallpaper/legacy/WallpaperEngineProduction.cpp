// Entrypoint for the legacy WallpaperEngine host (refactored into modular TUs).
#include "WallpaperApp.h"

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

void SendExistingCommand(std::wstring_view args) {
    const HWND existing = FindWindowW(kControlClass, nullptr);
    if (!existing) return;
    if (HasArg(args, L"--settings")) PostMessageW(existing, kShowSettings, 0, 0);
    else if (HasArg(args, L"--stop")) PostMessageW(existing, kSetEnabled, FALSE, 0);
    else if (HasArg(args, L"--resume")) PostMessageW(existing, kSetEnabled, TRUE, 0);
    else PostMessageW(existing, kShowSettings, 0, 0);
}

} // namespace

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
        // 宸茬粡鏈変竴涓疄渚嬪湪銆?*鍒粯璁ゅ畠鏀跺緱鍒板懡浠?*:涓€涓崱浣忕殑瀹炰緥绐楀彛杩樺湪,
        // FindWindowW 鎵惧緱鍒板畠,PostMessageW 涔?鎴愬姛"鈥斺€?娑堟伅鍙槸杩涗簡閭ｄ釜涓嶅啀
        // 璺戞秷鎭惊鐜殑闃熷垪,鐢ㄦ埛鐨勭偣鍑诲氨姝ゆ棤澹版秷澶?鑰屾垜浠繑鍥?0 琛ㄧず涓€鍒囬『鍒┿€?
        // 瑁佸喅鏄函閫昏緫閭ｄ唤(WhaleLockOwnership);杩欓噷鍙寜瀹冩敼閫€鍑虹爜,涓嶆潃浠讳綍杩涚▼銆?
        const bool healthy = whaledesk::lock_host::ExistingOwnerIsHealthy(
            kMutexName,
            static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::seconds>(
                    std::chrono::system_clock::now().time_since_epoch()).count()),
            whaledesk::lock_host::kDefaultOwnershipLeaseSeconds);
        // 5 = 宸叉湁瀹炰緥,浣嗗畠鍙兘鏀朵笉鍒板懡浠?鍗′綇鎴栧垽涓嶄簡)銆? = 姝ｅ父杞彂銆?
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
    if (HasArg(args, L"--settings")) app.ShowSettings();

    const int result = app.Run();
    if (SUCCEEDED(com)) CoUninitialize();
    CloseHandle(mutex);
    return result;
}
