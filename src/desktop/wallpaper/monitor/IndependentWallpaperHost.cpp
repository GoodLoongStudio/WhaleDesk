#include "whaledesk/IndependentWallpaperHost.h"
#include "whaledesk/AnimatedImageSequence.h"
#include "whaledesk/LayeredSceneRenderer.h"
#include "whaledesk/WhaleContentPackage.h"
#include "whaledesk/WhaleContentArchive.h"
#include "whaledesk/WhaleInputBusPublisher.h"
#include "whaledesk/WhaleSceneD2DRenderer.h"
#include "whaledesk/WhaleSceneD3D11Renderer.h"
#include "whaledesk/WhaleSceneRuntimeModel.h"
#include "whaledesk/WhaleSceneSerializer.h"
#include "whaledesk/WhaleSpriteBlendMode.h"
#include "whaledesk/WhaleSpriteEffectPolicy.h"
#include "whaledesk/WhaleSpriteMaskPolicy.h"
#include "whaledesk/WhaleVideoAssetPolicy.h"
#include "whaledesk/WhalePuppetMeshDeformer.h"
#include "whaledesk/WhaleScene3DMath.h"
#include "whaledesk/WhaleApplicationWallpaperHost.h"
#include "whaledesk/WhaleSceneTimelinePolicy.h"
#include "whaledesk/WhaleWallpaperAudioTap.h"
#include "whaledesk/VideoWallpaperPlayer.h"
#include "whaledesk/WallpaperSurfaceReveal.h"

#include <d2d1.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <sstream>
#include <string_view>
#include <utility>

using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;

namespace whaledesk {
namespace {

constexpr wchar_t kIndependentSurfaceClass[] = L"WhaleDesK.Native.IndependentWallpaperSurface";

// WALL-03 行为事件名:场景作者在 scene.json 的 behavior.transitions.event 里用这些
// 名字声明。宿主只负责"什么时候发生"——图与参数覆盖全部由 behavior 块声明,事件名
// 在这里和作者写的那一侧各出现一次,所以收敛成常量,两处不会漂移出不同的拼写。
constexpr std::wstring_view kBehaviorEventPointerEnter = L"pointerEnter";
constexpr std::wstring_view kBehaviorEventPointerLeave = L"pointerLeave";
constexpr std::wstring_view kBehaviorEventPointerPress = L"pointerPress";
constexpr std::wstring_view kBehaviorEventAudioBeat = L"audioBeat";

D2D1_RENDER_TARGET_PROPERTIES PixelRenderTargetProperties() {
    // Independent wallpaper HWND geometry is expressed in physical desktop pixels.
    // Keep Direct2D in the same coordinate system instead of letting desktop DPI
    // reinterpret those pixel dimensions as DIPs (which crops high-DPI wallpapers).
    return D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(),
        96.0f,
        96.0f);
}

fs::path CanonicalScenePackageRoot(const fs::path& source) {
    if (source.empty()) return {};
    std::error_code ec;
    // Content packages are installed as directories named <id>.wdwall or <id>.mdwall
    // (and legacy unpacked .mdwall folders); accept both extensions.
    if (fs::is_directory(source, ec) &&
        content::WhaleContentArchive::IsWallpaperExtension(source.extension().wstring()))
        return source;
    ec.clear();
    if (fs::is_regular_file(source, ec)) {
        fs::path current = source.parent_path();
        while (!current.empty()) {
            if (content::WhaleContentArchive::IsWallpaperExtension(current.extension().wstring())) return current;
            const fs::path parent = current.parent_path();
            if (parent == current) break;
            current = parent;
        }
    }
    return {};
}

bool CanonicalSceneUsesGpu(const fs::path& packageRoot, bool* usesGpu, std::wstring* error) {
    if (!usesGpu) return false;
    *usesGpu = false;
    content::LoadedWhaleContentPackage package;
    if (!content::WhaleContentPackage::Load(packageRoot, &package, error)) return false;
    content::SceneRuntimeDefinition definition;
    if (!content::WhaleSceneSerializer::DeserializePackage(package, &definition, error)) return false;
    for (const auto& material : definition.materials) {
        if (material.model == content::MaterialModel::Programmable) {
            *usesGpu = true;
            return true;
        }
    }
    for (const auto& node : definition.scene.nodes) {
        for (const auto& component : node.components) {
            if (component.kind == content::ComponentKind::ParticleSystem) {
                *usesGpu = true;
                return true;
            }
        }
    }
    if (content::SceneIsThreeD(definition.scene) ||
        content::SceneUsesNonNormalBlendMode(definition.scene) ||
        content::SceneUsesSpriteMask(definition.scene) ||
        content::SceneUsesSpriteEffect(definition.scene) ||
        content::SceneUsesVideoRenderer(definition.scene) ||
        content::SceneUsesPuppetMesh(definition.scene)) {
        *usesGpu = true;
        return true;
    }
    return true;
}

} // namespace

struct IndependentWallpaperHost::Impl {
    struct Slot {
        Impl* owner{};
        HWND window{};
        wallpaper::ResolvedMonitorWallpaper wallpaper;
        ComPtr<ID2D1HwndRenderTarget> renderTarget;
        ComPtr<ID2D1SolidColorBrush> brush;
        ComPtr<ID2D1Bitmap> bitmap;
        std::unique_ptr<wallpaper::AnimatedImageSequence> animation;
        unsigned animationFrame{~0u};
        std::unique_ptr<VideoWallpaperPlayer> video;
        std::unique_ptr<wallpaper::WhaleApplicationWallpaperHost> appHost;
        wallpaper::DesktopShellHost appShell;
        std::unique_ptr<content::WhaleSceneD2DRenderer> canonicalScene;
        std::unique_ptr<content::WhaleSceneD3D11Renderer> gpuScene;
        // Per slot, not per host: pointer coordinates are normalised against the
        // monitor the slot lives on, so the state that depends on that mapping must
        // be too. Reusing one normaliser across monitors would carry the previous
        // monitor's smoothing and edge state into the next frame.
        content::inputbus::PointerNormalizer pointer;
        // Wall-clock of the previous pointer sample for this slot, for the real frame
        // delta that PointerNormalizer's smoothing wants.
        double pointerSeconds{};
        // Scene time of this slot, advanced by real elapsed wall time — not by the tick
        // count. Per slot, not per host: two monitors draw at different times, and the
        // host-level accumulator this replaces made a 30fps session animate at half the
        // speed of a 60fps one.
        content::SceneClockDriver sceneClock;
        // Filled by SamplePointer; GetMonitorInfoW writes the whole struct.
        MONITORINFO monitorInfo{};
        // True only when the scene declares a press/click channel. Those are the two
        // channels that force click-through off, so this flag is what decides whether
        // the publisher is allowed to write them at all.
        bool pointerInteractive{};
        // WALL-03 行为事件的边沿检测:上一帧的指针 inside/down。与 InputBus 的边沿
        // 通道(kPointerEnter 等)无关 —— 那些只在场景声明了对应 input 通道时才会写;
        // 行为事件走 DispatchBehaviorEvent,不需要场景声明任何通道。per slot:两个
        // 显示器各自有自己的光标进出沿。
        bool hasPointerBehaviorFrame{};
        bool pointerBehaviorWasInside{};
        bool pointerBehaviorWasDown{};
        // WE-C1 / WE-C2: per-monitor performance state so one monitor can Pause/Throttle/Stop
        // (releasing its GPU/D2D/video resources) while sibling monitors keep rendering.
        wallpaper::PerformanceAction slotAction{wallpaper::PerformanceAction::Normal};
        int slotTargetFps{30};
        ULONGLONG lastTickMs{};
        bool stoppedByPolicy{};
        bool revealed{false};
        ULONGLONG startMs{0};
        std::wstring error;
    };

    // Audio is captured once per process, not per monitor: every slot shows the same
    // desktop session's sound, and one loopback client is all a device gives us.
    wallpaper::WhaleWallpaperAudioTap audioTap;

    HWND parent{};
    wallpaper::ScaleMode scaleMode{wallpaper::ScaleMode::Cover};
    float focalX{0.5f};
    float focalY{0.5f};
    IndependentVideoSettings videoSettings;
    bool paused{};
    bool webOnly{};
    std::wstring lastError;
    ComPtr<ID2D1Factory> d2dFactory;
    ComPtr<IWICImagingFactory> wicFactory;
    std::vector<std::unique_ptr<Slot>> slots;

    bool EnsureFactories() {
        if (!d2dFactory && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2dFactory.GetAddressOf()))) {
            lastError = L"Independent renderer 无法创建 Direct2D factory";
            return false;
        }
        if (!wicFactory && FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                                    IID_PPV_ARGS(wicFactory.GetAddressOf())))) {
            lastError = L"Independent renderer 无法创建 WIC factory";
            return false;
        }
        return true;
    }

    bool EnsureSurfaceClass() {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpfnWndProc = &Impl::SurfaceProc;
        wc.lpszClassName = kIndependentSurfaceClass;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = nullptr;
        if (RegisterClassExW(&wc)) return true;
        return GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
    }

    static LRESULT CALLBACK SurfaceProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
        auto* slot = reinterpret_cast<Slot*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            const auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
            slot = static_cast<Slot*>(create->lpCreateParams);
            if (slot) {
                slot->window = hwnd;
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(slot));
            }
        }
        if (!slot || !slot->owner) return DefWindowProcW(hwnd, message, wParam, lParam);
        switch (message) {
        case WM_NCHITTEST:
            return HTTRANSPARENT;
        case WM_ERASEBKGND:
            return 1;
        case WM_SIZE: {
            const UINT width = LOWORD(lParam);
            const UINT height = HIWORD(lParam);
            if (slot->renderTarget) slot->renderTarget->Resize(D2D1::SizeU(width, height));
            if (slot->gpuScene && width > 0 && height > 0) {
                std::wstring ignored;
                slot->gpuScene->Resize(width, height, &ignored);
            }
            return 0;
        }
        case WM_PAINT: {
            PAINTSTRUCT paint{};
            BeginPaint(hwnd, &paint);
            if (slot->wallpaper.kind != wallpaper::ResolvedWallpaperKind::Video) slot->owner->DrawSlot(*slot);
            EndPaint(hwnd, &paint);
            return 0;
        }
        case WM_DESTROY:
            slot->window = nullptr;
            return 0;
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    bool EnsureRenderTarget(Slot& slot) {
        if (slot.renderTarget) return true;
        if (!slot.window || !d2dFactory) return false;
        RECT rc{};
        if (!GetClientRect(slot.window, &rc)) return false;
        const UINT width = static_cast<UINT>(std::max<LONG>(1, rc.right - rc.left));
        const UINT height = static_cast<UINT>(std::max<LONG>(1, rc.bottom - rc.top));
        const auto properties = D2D1::HwndRenderTargetProperties(
            slot.window, D2D1::SizeU(width, height), D2D1_PRESENT_OPTIONS_IMMEDIATELY);
        if (FAILED(d2dFactory->CreateHwndRenderTarget(PixelRenderTargetProperties(), properties, slot.renderTarget.GetAddressOf()))) {
            slot.error = L"创建显示器 Direct2D surface 失败";
            return false;
        }
        if (FAILED(slot.renderTarget->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White), slot.brush.GetAddressOf()))) {
            slot.renderTarget.Reset();
            slot.error = L"创建显示器绘制 brush 失败";
            return false;
        }
        slot.renderTarget->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        return true;
    }

    bool LoadImage(Slot& slot) {
        if (slot.wallpaper.source.empty() || !EnsureRenderTarget(slot)) return false;
        ComPtr<IWICBitmapDecoder> decoder;
        if (FAILED(wicFactory->CreateDecoderFromFilename(slot.wallpaper.source.c_str(), nullptr, GENERIC_READ,
                                                         WICDecodeMetadataCacheOnLoad, decoder.GetAddressOf()))) return false;
        ComPtr<IWICBitmapFrameDecode> frame;
        if (FAILED(decoder->GetFrame(0, frame.GetAddressOf()))) return false;
        ComPtr<IWICFormatConverter> converter;
        if (FAILED(wicFactory->CreateFormatConverter(converter.GetAddressOf()))) return false;
        if (FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                         nullptr, 0.0, WICBitmapPaletteTypeMedianCut))) return false;
        wallpaper::AnimatedImageSequence sequence;
        if (LoadAnimatedImageSequence(slot.wallpaper.source.wstring(), &sequence)) {
            slot.animation = std::make_unique<wallpaper::AnimatedImageSequence>(std::move(sequence));
            slot.animationFrame = ~0u;
            return true;
        }
        return SUCCEEDED(slot.renderTarget->CreateBitmapFromWicBitmap(converter.Get(), nullptr, slot.bitmap.GetAddressOf()));
    }

    bool EnsureAnimationFrame(Slot& slot, double sceneSeconds) {
        if (!slot.animation || slot.animation->frames.empty() || !slot.renderTarget) return false;
        const unsigned index = wallpaper::AnimatedFrameIndex(*slot.animation, sceneSeconds);
        if (slot.bitmap && slot.animationFrame == index) return true;
        const auto& frame = slot.animation->frames[index];
        const D2D1_BITMAP_PROPERTIES properties = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        ComPtr<ID2D1Bitmap> bitmap;
        if (FAILED(slot.renderTarget->CreateBitmap(
                D2D1::SizeU(frame.width, frame.height), frame.bgra.data(), frame.width * 4u,
                properties, bitmap.GetAddressOf())))
            return false;
        slot.bitmap = bitmap;
        slot.animationFrame = index;
        return true;
    }

    void FallbackSlotToWhaleCloud(Slot& slot, const std::wstring& reason) {
        if (slot.appHost) {
            slot.appHost->Stop();
            slot.appHost.reset();
        }
        if (slot.video) {
            slot.video->Stop();
            slot.video.reset();
        }
        slot.gpuScene.reset();
        slot.canonicalScene.reset();
        slot.bitmap.Reset();
        slot.wallpaper.kind = wallpaper::ResolvedWallpaperKind::Scene;
        slot.wallpaper.sceneKey = L"aurora";
        slot.wallpaper.source.clear();
        slot.wallpaper.fallback = true;
        if (slot.wallpaper.fallbackReason.empty()) slot.wallpaper.fallbackReason = reason;
        slot.error = reason;
        if (slot.window) InvalidateRect(slot.window, nullptr, FALSE);
    }

    void ApplyVideoSettings(VideoWallpaperPlayer& player) const {
        player.SetLooping(videoSettings.looping);
        player.SetMuted(videoSettings.muted);
        player.SetVolume(videoSettings.volume);
        player.SetPlaybackRate(videoSettings.rate);
        player.SetScaling(scaleMode, focalX, focalY);
    }

    bool PrepareSlot(Slot& slot) {
        // WE-D4: Controlled Application (.exe) wallpaper hosted under a Job Object.
        if (!slot.wallpaper.source.empty() &&
            _wcsicmp(slot.wallpaper.source.extension().c_str(), L".exe") == 0) {
            wallpaper::ApplicationWallpaperSpec spec;
            spec.executablePath = slot.wallpaper.source.wstring();
            RECT desktopRect = slot.wallpaper.region;
            if (slot.window && IsWindow(slot.window)) GetWindowRect(slot.window, &desktopRect);
            slot.appHost = std::make_unique<wallpaper::WhaleApplicationWallpaperHost>();
            std::wstring appError;
            if (!slot.appHost->Start(spec, desktopRect, slot.appShell, &appError)) {
                FallbackSlotToWhaleCloud(slot, appError.empty() ? L"应用类壁纸启动失败，已回退鲸鱼云境" : appError);
            } else {
                slot.appHost->SetPaused(paused);
            }
            return true;
        }
        if (slot.wallpaper.kind == wallpaper::ResolvedWallpaperKind::Video) {
            slot.video = std::make_unique<VideoWallpaperPlayer>();
            ApplyVideoSettings(*slot.video);
            if (!slot.video->Start(slot.window, slot.wallpaper.source.wstring())) {
                const auto mediaError = slot.video->LastErrorText();
                FallbackSlotToWhaleCloud(slot, mediaError.empty() ? L"独立视频无法启动，已回退鲸鱼云境" : mediaError);
            } else {
                slot.video->SetPaused(paused);
            }
            return true;
        }
        if (slot.wallpaper.kind == wallpaper::ResolvedWallpaperKind::Image) {
            if (!LoadImage(slot)) FallbackSlotToWhaleCloud(slot, L"独立图片无法解码，已回退鲸鱼云境");
            return true;
        }
        if (slot.wallpaper.kind == wallpaper::ResolvedWallpaperKind::Scene) {
            const auto packageRoot = CanonicalScenePackageRoot(slot.wallpaper.source);
            if (!packageRoot.empty()) {
                bool useGpu = false;
                std::wstring backendError;
                if (!CanonicalSceneUsesGpu(packageRoot, &useGpu, &backendError)) {
                    FallbackSlotToWhaleCloud(slot, backendError.empty() ? L"外部 Scene 校验失败，已回退鲸鱼云境" : backendError);
                    return true;
                }
                if (useGpu) {
                    slot.gpuScene = std::make_unique<content::WhaleSceneD3D11Renderer>();
                    std::wstring error;
                    if (!slot.gpuScene->Load(packageRoot, slot.window, &error)) {
                        FallbackSlotToWhaleCloud(slot, error.empty() ? L"GPU Scene 加载失败，已回退鲸鱼云境" : error);
                    }
                    return true;
                }
            }

            if (!EnsureRenderTarget(slot)) return false;
            if (!packageRoot.empty()) {
                slot.canonicalScene = std::make_unique<content::WhaleSceneD2DRenderer>();
                std::wstring error;
                if (!slot.canonicalScene->Load(packageRoot, slot.renderTarget.Get(), &error)) {
                    FallbackSlotToWhaleCloud(slot, error.empty() ? L"外部 Scene 加载失败，已回退鲸鱼云境" : error);
                }
            }
            return true;
        }
        return EnsureRenderTarget(slot);
    }

    void FillBackground(Slot& slot, const D2D1_SIZE_F& size, const D2D1_COLOR_F& color) {
        slot.brush->SetColor(color);
        slot.renderTarget->FillRectangle(D2D1::RectF(0.0f, 0.0f, size.width, size.height), slot.brush.Get());
    }

    void DrawImage(Slot& slot, const D2D1_SIZE_F& target) {
        if (!slot.bitmap) return;
        FillBackground(slot, target, D2D1::ColorF(0.0f, 0.0f, 0.0f));
        const auto sourceSize = slot.bitmap->GetSize();
        const auto placement = wallpaper::ComputePlacement(sourceSize.width, sourceSize.height, target.width, target.height,
                                                            scaleMode, focalX, focalY);
        const D2D1_RECT_F source = D2D1::RectF(placement.source.left, placement.source.top,
                                               placement.source.right, placement.source.bottom);
        if (placement.tiled) {
            const float tileWidth = std::max(1.0f, placement.destination.right - placement.destination.left);
            const float tileHeight = std::max(1.0f, placement.destination.bottom - placement.destination.top);
            constexpr int kMaxTileDraws = 4096;
            int draws = 0;
            for (float y = 0.0f; y < target.height && draws < kMaxTileDraws; y += tileHeight) {
                for (float x = 0.0f; x < target.width && draws < kMaxTileDraws; x += tileWidth) {
                    slot.renderTarget->DrawBitmap(slot.bitmap.Get(), D2D1::RectF(x, y, x + tileWidth, y + tileHeight),
                                                  1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, &source);
                    ++draws;
                }
            }
            return;
        }
        slot.renderTarget->DrawBitmap(slot.bitmap.Get(),
            D2D1::RectF(placement.destination.left, placement.destination.top,
                        placement.destination.right, placement.destination.bottom),
            1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, &source);
    }

    void DrawWhaleCloud(Slot& slot, const D2D1_SIZE_F& size, float sceneSeconds) {
        const wallpaper::scenes::ScenePaintContext context{slot.renderTarget.Get(), slot.brush.Get(), sceneSeconds};
        if (wallpaper::scenes::PaintPackagedScene(L"WhaleCloud.mdwall", context, size)) return;
        wallpaper::scenes::PaintWhaleCloud(context, size);
    }

    void DrawNeonCity(Slot& slot, const D2D1_SIZE_F& size, float sceneSeconds) {
        const wallpaper::scenes::ScenePaintContext context{slot.renderTarget.Get(), slot.brush.Get(), sceneSeconds};
        if (wallpaper::scenes::PaintPackagedScene(L"NeonCity.mdwall", context, size)) return;
        wallpaper::scenes::PaintNeonCity(context, size);
    }

    void DrawMysticMoon(Slot& slot, const D2D1_SIZE_F& size, float sceneSeconds) {
        const wallpaper::scenes::ScenePaintContext context{slot.renderTarget.Get(), slot.brush.Get(), sceneSeconds};
        if (wallpaper::scenes::PaintPackagedScene(L"MysticMoon.mdwall", context, size)) return;
        wallpaper::scenes::PaintMysticMoon(context, size);
    }

    // Publishes the latest audio analysis and the pointer's per-monitor position into
    // a slot's scene runtime.
    //
    // Two deliberate omissions:
    //   * Nothing is published unless the scene declared the channel. InputBusPublisher
    //     enforces that, so a wallpaper that never mentions audio costs one mutex copy
    //     of an already-analysed frame and nothing else.
    //   * The audio tap is only started once a scene wallpapers exists. A user with no
    //     scene wallpaper should not have their sound card opened at all.
    // A wallpaper opts into taking the click only by declaring a channel that needs it.
    // Reading the declaration rather than a setting means a scene that never asks for
    // press input can never accidentally turn click-through off, and the question is
    // answered by the channel contract itself rather than by a list kept here.
    bool SceneWantsPointerPress(const content::WhaleSceneRuntime& runtime) const {
        const content::SceneRuntimeDefinition* definition = runtime.Definition();
        if (!definition) return false;
        std::vector<std::wstring_view> ids;
        ids.reserve(definition->inputs.size());
        for (const auto& input : definition->inputs) ids.push_back(input.id);
        return content::inputbus::DeclaresInteractiveInput(ids);
    }

    void PublishInputs(Slot& slot, double timeSeconds) {
        content::WhaleSceneRuntime* runtime = nullptr;
        if (slot.canonicalScene) runtime = slot.canonicalScene->Runtime();
        else if (slot.gpuScene) runtime = slot.gpuScene->Runtime();
        if (!runtime) return;

        content::InputBusPublisher publisher(*runtime);
        content::inputbus::AudioSpectrumFrame audio;
        const bool hasAudio = audioTap.LatestFrame(&audio);
        if (hasAudio) publisher.PublishAudio(audio);
        slot.pointerInteractive = SceneWantsPointerPress(*runtime);
        const auto pointer = SamplePointer(slot, timeSeconds);
        publisher.PublishPointer(pointer, slot.pointerInteractive);

        // WALL-03 行为事件派发。保持在 Draw 之前 —— 与 InputBus 同一条时序约定,
        // 派发晚了行为过渡就会晚一帧才开始。场景没声明 behavior 时
        // DispatchBehaviorEvent 是廉价 no-op(graph 未构建直接返回 false),每帧
        // 无条件调用没有成本。
        if (slot.hasPointerBehaviorFrame) {
            if (pointer.inside && !slot.pointerBehaviorWasInside) {
                runtime->DispatchBehaviorEvent(kBehaviorEventPointerEnter);
            } else if (!pointer.inside && slot.pointerBehaviorWasInside) {
                runtime->DispatchBehaviorEvent(kBehaviorEventPointerLeave);
            }
            if (pointer.down && !slot.pointerBehaviorWasDown) {
                runtime->DispatchBehaviorEvent(kBehaviorEventPointerPress);
            }
        }
        // 首帧不派发边沿事件:刚启动时"上一帧状态"不存在,把默认 false 当作上一帧
        // 会让每台显示器在启动那一刻凭空收到一次 enter。
        slot.hasPointerBehaviorFrame = true;
        slot.pointerBehaviorWasInside = pointer.inside;
        slot.pointerBehaviorWasDown = pointer.down;
        // 音频节拍:AudioSpectrumFrame.beat 是 onset 检测器的边沿输出(onset 帧
        // true,其余帧 false),所以这里不需要自己的上一帧状态 —— beat==true 的帧
        // 就是事件帧。
        if (hasAudio && audio.beat) {
            runtime->DispatchBehaviorEvent(kBehaviorEventAudioBeat);
        }
    }

    // Global cursor position, attributed to this slot's monitor and normalised against
    // that monitor's pixel size — never against the virtual desktop, because a
    // wallpaper has no business knowing the desktop layout or which side of it is on.
    content::inputbus::PointerNormalizer::Result SamplePointer(Slot& slot, double timeSeconds) {
        content::inputbus::PointerNormalizer::Result result;
        RECT monitor{};
        HMONITOR handle = nullptr;
        POINT cursor{};
        if (!GetCursorPos(&cursor)) return result;
        // MONITOR_DEFAULTTONEAREST so a cursor parked between monitors still resolves
        // to a real rect rather than failing open.
        handle = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
        if (!handle || !GetMonitorInfoW(handle, &slot.monitorInfo)) return result;
        monitor = slot.monitorInfo.rcMonitor;

        const long width = monitor.right - monitor.left;
        const long height = monitor.bottom - monitor.top;
        if (width <= 0 || height <= 0) return result;
        slot.pointer.Configure(width, height);

        content::inputbus::PointerSample sample;
        sample.x = cursor.x - monitor.left;
        sample.y = cursor.y - monitor.top;
        const bool inside = cursor.x >= monitor.left && cursor.x < monitor.right &&
                            cursor.y >= monitor.top && cursor.y < monitor.bottom;
        sample.inside = inside;
        // GetAsyncKeyState is read rather than tracked from WM_INPUT on purpose: the
        // wallpaper surface never takes focus, so it never receives mouse messages.
        sample.down = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;

        // A frame delta of zero would make Smooth() substitute 1/60, so pass the real
        // elapsed time and let the low-pass track the actual render rate. The previous
        // stamp lives on the slot, not in a function-local static: two monitors draw at
        // different times, and a shared static would hand one monitor the other's delta.
        const double delta = slot.pointerSeconds > 0.0 ? timeSeconds - slot.pointerSeconds : 0.0;
        slot.pointerSeconds = timeSeconds;
        result = slot.pointer.Apply(sample, delta);
        return result;
    }

    void ReleaseSlotResources(Slot& slot) {
        if (slot.appHost) {
            slot.appHost->Stop();
            slot.appHost.reset();
        }
        if (slot.video) {
            slot.video->Stop();
            slot.video.reset();
        }
        slot.gpuScene.reset();
        slot.canonicalScene.reset();
        slot.animation.reset();
        slot.animationFrame = ~0u;
        slot.bitmap.Reset();
        slot.brush.Reset();
        slot.renderTarget.Reset();
    }

    void ApplySlotPerformance(Slot& slot, wallpaper::PerformanceAction action, int targetFps) {
        slot.slotAction = action;
        slot.slotTargetFps = targetFps;
        const bool stop = action == wallpaper::PerformanceAction::Stop;
        const bool pause = paused || action == wallpaper::PerformanceAction::Pause || stop;

        if (stop) {
            if (!slot.stoppedByPolicy) {
                slot.sceneClock.Pause();
                ReleaseSlotResources(slot);
                if (slot.window && IsWindow(slot.window)) ShowWindow(slot.window, SW_HIDE);
                slot.stoppedByPolicy = true;
            }
            return;
        }

        if (slot.stoppedByPolicy) {
            slot.stoppedByPolicy = false;
            slot.revealed = false;
            slot.startMs = GetTickCount64();
            PrepareSlot(slot);
            const bool waitingForVideo =
                slot.wallpaper.kind == wallpaper::ResolvedWallpaperKind::Video && slot.video != nullptr;
            if (!waitingForVideo) {
                if (!slot.appHost) DrawSlot(slot);
                slot.revealed = true;
                if (slot.window && IsWindow(slot.window)) {
                    ShowWindow(slot.window, SW_SHOWNOACTIVATE);
                    // DXGI_SWAP_EFFECT_DISCARD may drop a Present performed while hidden.
                    if (slot.gpuScene) DrawSlot(slot);
                    SetWindowPos(slot.window, HWND_BOTTOM, 0, 0, 0, 0,
                                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
                }
            }
        }

        if (slot.appHost) slot.appHost->SetPaused(pause);
        if (slot.video) slot.video->SetPaused(pause);
        if (pause) slot.sceneClock.Pause();
        else slot.sceneClock.Resume();
    }

    void DrawSlot(Slot& slot) {
        if (slot.stoppedByPolicy) return;
        // Input is published before the draw, not after: the bindings that read
        // input://* are evaluated during Draw, so a value written afterwards would
        // only ever affect the following frame and make every reaction one frame late.
        const double wallSeconds = static_cast<double>(GetTickCount64()) / 1000.0;
        // Scene time advances by real elapsed wall time, through this slot's own clock.
        // Paused, Advance() returns the frozen value and books the wall delta into
        // SkippedWallSeconds instead of the animation; resumed, the driver has already
        // dropped its wall stamp, so this frame's delta is 0 and the paused span is not
        // paid back in one jump. A scene painted twice in one tick advances once.
        const double sceneSeconds = slot.sceneClock.Step(wallSeconds);
        // Pointer input keeps using wall-clock delta: it describes how fast the cursor
        // is moving, which is not a function of scene time (paused or not).
        PublishInputs(slot, wallSeconds);
        // The renderers take float; SceneClock keeps double so a run measured in days
        // does not lose the sub-frame increments to repeated narrowing.
        const float sceneTime = static_cast<float>(sceneSeconds);
        if (slot.gpuScene) {
            std::wstring error;
            if (!slot.gpuScene->Draw(sceneTime, &error)) {
                FallbackSlotToWhaleCloud(slot, error.empty() ? L"GPU Scene 绘制失败，已回退鲸鱼云境" : error);
            }
            return;
        }

        if (!EnsureRenderTarget(slot) || !slot.brush || !slot.renderTarget) return;
        RECT rc{};
        GetClientRect(slot.window, &rc);
        const D2D1_SIZE_F size = D2D1::SizeF(static_cast<float>(std::max<LONG>(1, rc.right - rc.left)),
                                              static_cast<float>(std::max<LONG>(1, rc.bottom - rc.top)));
        slot.renderTarget->BeginDraw();
        slot.renderTarget->SetTransform(D2D1::Matrix3x2F::Identity());
        slot.renderTarget->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f));
        if (slot.wallpaper.kind == wallpaper::ResolvedWallpaperKind::Image &&
            (slot.animation ? EnsureAnimationFrame(slot, sceneSeconds) : slot.bitmap)) {
            DrawImage(slot, size);
        } else if (slot.canonicalScene) {
            std::wstring error;
            if (!slot.canonicalScene->Draw(sceneTime, size, &error)) {
                FallbackSlotToWhaleCloud(slot, error.empty() ? L"外部 Scene 绘制失败，已回退鲸鱼云境" : error);
                DrawWhaleCloud(slot, size, sceneTime);
            }
        } else if (slot.wallpaper.sceneKey == L"neon") {
            DrawNeonCity(slot, size, sceneTime);
        } else if (slot.wallpaper.sceneKey == L"grid") {
            DrawMysticMoon(slot, size, sceneTime);
        } else {
            DrawWhaleCloud(slot, size, sceneTime);
        }
        const HRESULT hr = slot.renderTarget->EndDraw();
        if (hr == D2DERR_RECREATE_TARGET) {
            slot.canonicalScene.reset();
            slot.bitmap.Reset();
            slot.brush.Reset();
            slot.renderTarget.Reset();
            if (slot.wallpaper.kind == wallpaper::ResolvedWallpaperKind::Image) {
                if (!LoadImage(slot)) FallbackSlotToWhaleCloud(slot, L"Direct2D 设备恢复后图片重载失败，已回退鲸鱼云境");
            } else if (slot.wallpaper.kind == wallpaper::ResolvedWallpaperKind::Scene) {
                PrepareSlot(slot);
            }
        }
    }

    static bool SameWallpaperSlot(const Slot& existing,
                                const wallpaper::ResolvedMonitorWallpaper& next,
                                const RECT& clipped) noexcept {
        if (!existing.window || !IsWindow(existing.window) || !existing.error.empty()) return false;
        if (_wcsicmp(existing.wallpaper.monitorId.c_str(), next.monitorId.c_str()) != 0) return false;
        if (existing.wallpaper.kind != next.kind || existing.wallpaper.fallback != next.fallback) return false;
        if (existing.wallpaper.wallpaperId != next.wallpaperId ||
            existing.wallpaper.sceneKey != next.sceneKey ||
            existing.wallpaper.source != next.source) {
            return false;
        }
        return EqualRect(&existing.wallpaper.region, &clipped) != FALSE;
    }

    bool Start(HWND parentWindow, const std::vector<wallpaper::ResolvedMonitorWallpaper>& wallpapers,
               wallpaper::ScaleMode nextScaleMode, float nextFocalX, float nextFocalY,
               const IndependentVideoSettings& settings) {
        lastError.clear();
        if (!parentWindow || wallpapers.empty()) {
            Stop();
            lastError = L"Independent wallpaper 参数无效";
            return false;
        }
        if (!EnsureFactories() || !EnsureSurfaceClass()) {
            Stop();
            return false;
        }

        RECT parentRect{};
        if (!GetClientRect(parentWindow, &parentRect)) {
            Stop();
            lastError = L"Independent parent 没有有效客户区";
            return false;
        }

        const bool sameParent = (parent == parentWindow);
        const bool scalingChanged = (scaleMode != nextScaleMode ||
                                     std::fabs(focalX - wallpaper::ClampFocal(nextFocalX)) > 0.001f ||
                                     std::fabs(focalY - wallpaper::ClampFocal(nextFocalY)) > 0.001f);

        struct DesiredEntry {
            wallpaper::ResolvedMonitorWallpaper resolved;
            RECT clipped{};
            int reuseIndex{-1};
        };
        std::vector<DesiredEntry> desired;
        desired.reserve(wallpapers.size());
        std::vector<bool> keepExisting(slots.size(), false);
        bool hasWeb = false;
        bool hasScene = false;

        for (const auto& resolved : wallpapers) {
            if (resolved.kind == wallpaper::ResolvedWallpaperKind::Web) {
                hasWeb = true;
                continue;
            }
            RECT clipped{};
            if (!IntersectRect(&clipped, &resolved.region, &parentRect)) continue;
            if (clipped.right <= clipped.left || clipped.bottom <= clipped.top) continue;

            DesiredEntry entry{resolved, clipped, -1};
            entry.resolved.region = clipped;
            if (sameParent) {
                for (std::size_t i = 0; i < slots.size(); ++i) {
                    if (keepExisting[i] || !slots[i]) continue;
                    const bool imageOrVideo = resolved.kind == wallpaper::ResolvedWallpaperKind::Image ||
                                              resolved.kind == wallpaper::ResolvedWallpaperKind::Video;
                    if (scalingChanged && imageOrVideo) continue;
                    if (SameWallpaperSlot(*slots[i], resolved, clipped)) {
                        entry.reuseIndex = static_cast<int>(i);
                        keepExisting[i] = true;
                        break;
                    }
                }
            }
            if (resolved.kind == wallpaper::ResolvedWallpaperKind::Scene) hasScene = true;
            desired.push_back(std::move(entry));
        }

        // Hold replaced slots alive until incoming replacements are prepared,
        // drawn, and visible so switching wallpapers never exposes a black gap.
        std::vector<std::unique_ptr<Slot>> retiredSlots;
        for (std::size_t i = 0; i < slots.size(); ++i) {
            if (keepExisting[i] || !slots[i]) continue;
            retiredSlots.push_back(std::move(slots[i]));
        }
        auto destroyRetiredSlots = [&]() {
            for (auto& oldSlot : retiredSlots) {
                if (!oldSlot) continue;
                ReleaseSlotResources(*oldSlot);
                if (oldSlot->window && IsWindow(oldSlot->window)) DestroyWindow(oldSlot->window);
            }
            retiredSlots.clear();
        };

        parent = parentWindow;
        scaleMode = nextScaleMode;
        focalX = wallpaper::ClampFocal(nextFocalX);
        focalY = wallpaper::ClampFocal(nextFocalY);
        videoSettings = settings;
        webOnly = desired.empty() && hasWeb;

        // Opening the sound card is a side effect the user would notice, so it happens
        // only when at least one non-Web slot is going to run a Scene wallpaper.
        if (hasScene) audioTap.Start();
        else audioTap.Stop();

        if (desired.empty()) {
            destroyRetiredSlots();
            slots.clear();
            return webOnly;
        }

        std::vector<std::unique_ptr<Slot>> nextSlots;
        nextSlots.reserve(desired.size());
        for (auto& entry : desired) {
            if (entry.reuseIndex >= 0 && slots[static_cast<std::size_t>(entry.reuseIndex)]) {
                auto reused = std::move(slots[static_cast<std::size_t>(entry.reuseIndex)]);
                reused->wallpaper = entry.resolved;
                if (reused->video) ApplyVideoSettings(*reused->video);
                nextSlots.push_back(std::move(reused));
                continue;
            }

            auto slot = std::make_unique<Slot>();
            slot->owner = this;
            slot->wallpaper = entry.resolved;
            slot->window = CreateWindowExW(
                WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
                kIndependentSurfaceClass,
                L"",
                WS_CHILD | WS_CLIPSIBLINGS,
                entry.clipped.left,
                entry.clipped.top,
                entry.clipped.right - entry.clipped.left,
                entry.clipped.bottom - entry.clipped.top,
                parent,
                nullptr,
                GetModuleHandleW(nullptr),
                slot.get());
            if (!slot->window) {
                lastError = L"创建 Independent 显示器 Surface 失败，Win32=" + std::to_wstring(GetLastError());
                destroyRetiredSlots();
                slots = std::move(nextSlots);
                Stop();
                return false;
            }
            // Started here and only here: PrepareSlot also runs on Direct2D device-loss
            // recovery, and resetting the scene clock there would restart every animation
            // at t=0 — a jump the user would see as "the wallpaper blinked".
            slot->sceneClock.Start(0.0);
            if (paused) slot->sceneClock.Pause();
            slot->startMs = GetTickCount64();
            slot->revealed = false;
            PrepareSlot(*slot);
            const bool waitingForVideo =
                slot->wallpaper.kind == wallpaper::ResolvedWallpaperKind::Video && slot->video != nullptr;
            if (!waitingForVideo) {
                if (!slot->appHost) DrawSlot(*slot);
                slot->revealed = true;
                SetWindowPos(slot->window, HWND_TOP, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
                ShowWindow(slot->window, SW_SHOWNOACTIVATE);
                // DXGI_SWAP_EFFECT_DISCARD may drop a Present performed while hidden.
                if (slot->gpuScene) DrawSlot(*slot);
            }
            nextSlots.push_back(std::move(slot));
        }

        destroyRetiredSlots();
        for (auto& slot : nextSlots) {
            if (slot && slot->revealed && slot->window && IsWindow(slot->window)) {
                // 沉到图标层下面。盖在快捷方式上时，双击不会执行。
                SetWindowPos(slot->window, HWND_BOTTOM, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            }
        }
        slots = std::move(nextSlots);
        return !slots.empty();
    }

    void Stop() {
        for (auto& slot : slots) {
            if (!slot) continue;
            ReleaseSlotResources(*slot);
            if (slot->window && IsWindow(slot->window)) DestroyWindow(slot->window);
        }
        slots.clear();
        audioTap.Stop();
        parent = nullptr;
        paused = false;
        webOnly = false;
    }
};

IndependentWallpaperHost::IndependentWallpaperHost() : impl_(std::make_unique<Impl>()) {}
IndependentWallpaperHost::~IndependentWallpaperHost() = default;

bool IndependentWallpaperHost::Start(HWND parentWindow,
                                     const std::vector<wallpaper::ResolvedMonitorWallpaper>& wallpapers,
                                     wallpaper::ScaleMode scaleMode,
                                     float focalX,
                                     float focalY,
                                     const IndependentVideoSettings& videoSettings) {
    return impl_ && impl_->Start(parentWindow, wallpapers, scaleMode, focalX, focalY, videoSettings);
}

void IndependentWallpaperHost::Stop() {
    if (impl_) impl_->Stop();
}

void IndependentWallpaperHost::Tick(int targetFps) {
    // targetFps no longer drives scene time: each slot advances by the wall time that
    // actually elapsed between its frames (see DrawSlot). Per-slot throttle/pause/stop
    // actions from WE-C2 are respected independently here.
    if (!impl_ || impl_->paused || impl_->slots.empty()) return;
    const ULONGLONG nowMs = GetTickCount64();
    for (auto& slot : impl_->slots) {
        if (!slot || slot->stoppedByPolicy) continue;
        if (slot->slotAction == wallpaper::PerformanceAction::Pause ||
            slot->slotAction == wallpaper::PerformanceAction::Stop) continue;
        if (slot->slotAction == wallpaper::PerformanceAction::Throttle) {
            const int fps = std::max(1, slot->slotTargetFps > 0 ? slot->slotTargetFps : targetFps);
            const ULONGLONG minInterval = static_cast<ULONGLONG>(std::max(16, 1000 / fps));
            if (slot->lastTickMs != 0 && nowMs - slot->lastTickMs < minInterval) continue;
        }
        slot->lastTickMs = nowMs;
        if (slot->appHost) {
            if (!slot->appHost->EmbeddedWindow()) {
                slot->appHost->TryDiscoverAndEmbed(slot->appShell);
            }
        } else if (slot->video) {
            slot->video->Tick();
            if (!slot->revealed &&
                (slot->video->FirstFrameReady() ||
                 (nowMs - slot->startMs) >= wallpaper::reveal::kVideoRevealFallbackMs)) {
                slot->revealed = true;
                if (slot->window && IsWindow(slot->window)) {
                    ShowWindow(slot->window, SW_SHOWNOACTIVATE);
                    SetWindowPos(slot->window, HWND_BOTTOM, 0, 0, 0, 0,
                                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
                }
                slot->video->UpdateVideo();
            }
            const auto error = slot->video->LastErrorText();
            if (!error.empty()) slot->error = error;
        } else if (slot->window) {
            InvalidateRect(slot->window, nullptr, FALSE);
        }
    }
}

void IndependentWallpaperHost::SetPaused(bool paused) {
    if (!impl_) return;
    impl_->paused = paused;
    for (auto& slot : impl_->slots) {
        if (!slot) continue;
        if (slot->stoppedByPolicy) continue;
        const bool effectivePause = paused || slot->slotAction == wallpaper::PerformanceAction::Pause ||
                                    slot->slotAction == wallpaper::PerformanceAction::Stop;
        if (slot->appHost) slot->appHost->SetPaused(effectivePause);
        if (slot->video) slot->video->SetPaused(effectivePause);
        if (effectivePause) slot->sceneClock.Pause(); else slot->sceneClock.Resume();
    }
}

void IndependentWallpaperHost::ApplyPerMonitorPerformance(const std::vector<IndependentSlotPerformance>& actions) {
    if (!impl_ || impl_->slots.empty() || actions.empty()) return;
    for (auto& slot : impl_->slots) {
        if (!slot) continue;
        for (const auto& entry : actions) {
            if (_wcsicmp(slot->wallpaper.monitorId.c_str(), entry.monitorId.c_str()) == 0) {
                impl_->ApplySlotPerformance(*slot, entry.action, entry.targetFps);
                break;
            }
        }
    }
}

void IndependentWallpaperHost::SetVideoSettings(const IndependentVideoSettings& settings) {
    if (!impl_) return;
    impl_->videoSettings = settings;
    for (auto& slot : impl_->slots) {
        if (!slot || !slot->video) continue;
        impl_->ApplyVideoSettings(*slot->video);
    }
}

bool IndependentWallpaperHost::RestartVideos() {
    if (!impl_) return false;
    bool found = false;
    bool ok = true;
    for (auto& slot : impl_->slots) {
        if (!slot || !slot->video) continue;
        found = true;
        if (!slot->video->Restart()) ok = false;
    }
    return found && ok;
}

bool IndependentWallpaperHost::SeekVideosRelativeSeconds(double seconds) {
    if (!impl_) return false;
    bool found = false;
    bool ok = true;
    for (auto& slot : impl_->slots) {
        if (!slot || !slot->video) continue;
        found = true;
        if (!slot->video->SeekRelativeSeconds(seconds)) ok = false;
    }
    return found && ok;
}

bool IndependentWallpaperHost::Active() const {
    if (!impl_) return false;
    if (impl_->webOnly && impl_->parent && IsWindow(impl_->parent)) return true;
    if (impl_->slots.empty()) return false;
    return std::all_of(impl_->slots.begin(), impl_->slots.end(), [](const auto& slot) {
        return slot && slot->window && IsWindow(slot->window);
    });
}

bool IndependentWallpaperHost::WebOnly() const {
    return impl_ && impl_->webOnly;
}

bool IndependentWallpaperHost::AnySlotReady() const {
    if (!impl_ || impl_->slots.empty()) return true;
    return std::any_of(impl_->slots.begin(), impl_->slots.end(), [](const auto& slot) {
        return slot && slot->revealed;
    });
}

bool IndependentWallpaperHost::HasVideo() const {
    if (!impl_) return false;
    return std::any_of(impl_->slots.begin(), impl_->slots.end(), [](const auto& slot) {
        return slot && slot->video != nullptr;
    });
}

std::wstring IndependentWallpaperHost::LastErrorText() const {
    if (!impl_) return L"Independent wallpaper host unavailable";
    if (!impl_->lastError.empty()) return impl_->lastError;
    for (const auto& slot : impl_->slots) if (slot && !slot->error.empty()) return slot->error;
    return {};
}

std::wstring IndependentWallpaperHost::DiagnosticsText() const {
    if (!impl_) return L"Independent wallpaper host unavailable";
    if (impl_->webOnly) return L"独立模式当前屏幕均由 WebView2 Surface 接管";
    std::size_t videos = 0;
    std::size_t images = 0;
    std::size_t scenes = 0;
    std::size_t canonicalScenes = 0;
    std::size_t gpuScenes = 0;
    std::size_t fallbacks = 0;
    for (const auto& slot : impl_->slots) {
        if (!slot) continue;
        if (slot->video) ++videos;
        else if (slot->wallpaper.kind == wallpaper::ResolvedWallpaperKind::Image) ++images;
        else ++scenes;
        if (slot->canonicalScene || slot->gpuScene) ++canonicalScenes;
        if (slot->gpuScene) ++gpuScenes;
        if (slot->wallpaper.fallback) ++fallbacks;
    }
    std::wostringstream text;
    text << impl_->slots.size() << L" 个独立 Surface · Scene " << scenes << L" · Canonical " << canonicalScenes
         << L" · GPU " << gpuScenes << L" · 图片 " << images << L" · 视频 " << videos;
    if (fallbacks > 0) text << L" · fallback " << fallbacks;
    // The tap failing is not fatal — scenes simply never see audio — but it is invisible
    // otherwise, and "why does my audio-reactive wallpaper not react" is exactly the
    // report that would otherwise take a support round trip.
    const std::wstring audioError = impl_->audioTap.LastErrorText();
    if (!audioError.empty()) text << L" · 音频采集未生效:" << audioError;
    // "被挡住的那段时间没有算进动画" is the whole point of the scene clock, and when a
    // user asks why the sky did not move while they were away, this number is the answer.
    // Reported only past half a second so an ordinary paused tick does not look like an
    // incident.
    double skippedWall = 0.0;
    for (const auto& slot : impl_->slots) if (slot) skippedWall += slot->sceneClock.SkippedWallSeconds();
    if (skippedWall >= 0.5) {
        text << L" · 场景时间跳过 " << static_cast<long long>(skippedWall + 0.5) << L" 秒(不计入动画)";
    }
    const auto error = LastErrorText();
    if (!error.empty()) text << L" · " << error;
    return text.str();
}

} // namespace whaledesk