// Renders a textured sprite and an analytic comet through the D3D11 backend and
// reads both final frames back.
//
// Why this file exists: the D3D11 textured draw path (SpriteDrawPath::SpriteTexture +
// WhaleBuiltinTextured + t0) has been compiled and linked for a while, and until now
// that was all the evidence it ever had. "It compiles" is not "it draws" — an HLSL
// shader is compiled at runtime by D3DCompile, so a broken shader, a missing t0 bind or
// a wrong sampler would all survive every compile-and-link gate in this repository.
//
// So this draws one frame into a real swap chain, copies the scene colour target out of
// the GPU, and asserts on two specific pixels. The shim clears to opaque black and the
// texture is flat magenta; the sprite is deliberately half-scale so both are visible:
//
//   · centre is magenta -> the texture was sampled and written (the path ran)
//   · corner is black   -> the clear survived, so the magenta is a sprite and not the
//                          whole target having been filled with the texture's colour
//
// The second assertion is the one a naive `any pixel is magenta` check would miss. It
// matters more than it looks: the D2D path's own textured test deliberately uses
// scale 1.0 and asserts full coverage, which is the right thing for *that* test and the
// wrong thing here — full coverage cannot distinguish a drawn sprite from a fill.
//
// The fixture here is deliberately separate from the one verify-scene-fixture-parity.sh
// pins. That one exists to prove a *scene document* is well formed on every machine and
// is rendered by the D2D backend; this one exists to put one textured sprite in front of
// a D3D11 device. It is minimal on purpose — one node, one transform, one sprite — so
// that a failure means the textured path and nothing else.
#include "whaledesk/WhaleAnalyticParticleField.h"
#include "whaledesk/WhaleSceneD3D11Renderer.h"
#include "whaledesk/WhaleSceneRuntime.h"

#include <windows.h>
#include <d3d11.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;

using whaledesk::content::WhaleSceneD3D11Renderer;

namespace {

constexpr wchar_t kTestWindowClass[] = L"WhaleDesK.SceneD3D11.SelfTest";
constexpr unsigned kSurfaceSize = 64;

int failures = 0;
void Step(bool ok, const char* what) {
    std::printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++failures;
}

// Printed *before* each risky call rather than after. The first run died with
// 0xC0000005 and, with default buffering, took everything it had printed with it — so
// there was nothing to read and nothing to conclude. With unbuffered stdout and a line
// emitted before each phase, the last line before the silence names the phase that
// died, which is the only way to diagnose an access violation I cannot reproduce
// locally.
void Phase(const char* what) { std::printf("  -- %s\n", what); }

bool WriteTextFile(const fs::path& path, std::string_view text) {
    std::ofstream out(path, std::ios::binary);
    if (!out) return false;
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    return static_cast<bool>(out);
}

// A 2x2 flat magenta PNG, written through WIC so the bytes are a real PNG rather than a
// hand-rolled one (the loader decodes with WIC anyway, so writing with WIC is the honest
// round trip). Magenta because the shim clears to opaque black: no other colour in this
// scene is anywhere near it.
bool WriteMagentaPng(IWICImagingFactory* factory, const fs::path& path) {
    if (!factory) return false;
    constexpr UINT8 kMagentaBgra[4] = {0xB0, 0x00, 0xB0, 0xFF};

    ComPtr<IWICBitmap> bitmap;
    if (FAILED(factory->CreateBitmap(2, 2, GUID_WICPixelFormat32bppPBGRA,
                                     WICBitmapCacheOnLoad, bitmap.GetAddressOf())))
        return false;
    WICRect rect{0, 0, 2, 2};
    ComPtr<IWICBitmapLock> lock;
    if (FAILED(bitmap->Lock(&rect, WICBitmapLockWrite, lock.GetAddressOf()))) return false;
    UINT stride = 0;
    UINT bytes = 0;
    BYTE* data = nullptr;
    if (FAILED(lock->GetStride(&stride)) || FAILED(lock->GetDataPointer(&bytes, &data)) || !data)
        return false;
    for (UINT y = 0; y < 2; ++y) {
        for (UINT x = 0; x < 2; ++x) {
            BYTE* pixel = data + static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(x) * 4u;
            pixel[0] = kMagentaBgra[0];
            pixel[1] = kMagentaBgra[1];
            pixel[2] = kMagentaBgra[2];
            pixel[3] = kMagentaBgra[3];
        }
    }
    lock.Reset();

    ComPtr<IWICStream> stream;
    if (FAILED(factory->CreateStream(stream.GetAddressOf()))) return false;
    if (FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))) return false;
    ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.GetAddressOf())))
        return false;
    // This block is deliberately identical to WhaleSceneD2DRenderer's WriteSelfTestPng,
    // which is proven on this exact runner. My first version drifted from it in two ways —
    // it passed nullptr for the frame's property bag and it called
    // SetPixelFormat(PBGRA), which PNG does not support. Neither was the crash, but
    // "identical to the path that works" is worth more here than a shorter version.
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> options;
    if (FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))) return false;
    if (FAILED(encoder->CreateNewFrame(frame.GetAddressOf(), options.GetAddressOf()))) return false;
    if (FAILED(frame->Initialize(nullptr))) return false;
    if (FAILED(frame->SetSize(2, 2))) return false;
    if (FAILED(frame->WriteSource(bitmap.Get(), nullptr))) return false;
    if (FAILED(frame->Commit())) return false;
    return SUCCEEDED(encoder->Commit());
}

// Writes an 8x2 grayscale mask PNG:
//   x=0..1: opaque black (0)   -> masked out
//   x=2..3: opaque gray  (128) -> ~50% blend
//   x=4..7: opaque white (255) -> fully visible
bool WriteThreeStepMaskPng(IWICImagingFactory* factory, const fs::path& path) {
    if (!factory) return false;
    ComPtr<IWICBitmap> bitmap;
    if (FAILED(factory->CreateBitmap(8, 2, GUID_WICPixelFormat32bppPBGRA,
                                     WICBitmapCacheOnLoad, bitmap.GetAddressOf())))
        return false;
    WICRect rect{0, 0, 8, 2};
    ComPtr<IWICBitmapLock> lock;
    if (FAILED(bitmap->Lock(&rect, WICBitmapLockWrite, lock.GetAddressOf()))) return false;
    UINT stride = 0;
    UINT bytes = 0;
    BYTE* data = nullptr;
    if (FAILED(lock->GetStride(&stride)) || FAILED(lock->GetDataPointer(&bytes, &data)) || !data)
        return false;
    for (UINT y = 0; y < 2; ++y) {
        for (UINT x = 0; x < 8; ++x) {
            const BYTE v = x < 2 ? 0x00 : (x < 4 ? 0x80 : 0xFF);
            BYTE* pixel = data + static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(x) * 4u;
            pixel[0] = v;
            pixel[1] = v;
            pixel[2] = v;
            pixel[3] = 0xFF;
        }
    }
    lock.Reset();

    ComPtr<IWICStream> stream;
    if (FAILED(factory->CreateStream(stream.GetAddressOf()))) return false;
    if (FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))) return false;
    ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.GetAddressOf())))
        return false;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> options;
    if (FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))) return false;
    if (FAILED(encoder->CreateNewFrame(frame.GetAddressOf(), options.GetAddressOf()))) return false;
    if (FAILED(frame->Initialize(nullptr))) return false;
    if (FAILED(frame->SetSize(8, 2))) return false;
    if (FAILED(frame->WriteSource(bitmap.Get(), nullptr))) return false;
    if (FAILED(frame->Commit())) return false;
    return SUCCEEDED(encoder->Commit());
}

// Writes an 8x2 two-frame horizontal spritesheet PNG:
//   left half  (x=0..3, frame 0): opaque pure RED   (B=0, G=0, R=255, A=255)
//   right half (x=4..7, frame 1): opaque pure GREEN (B=0, G=255, R=0, A=255)
bool WriteTwoFrameParticleSheetPng(IWICImagingFactory* factory, const fs::path& path) {
    if (!factory) return false;
    ComPtr<IWICBitmap> bitmap;
    if (FAILED(factory->CreateBitmap(8, 2, GUID_WICPixelFormat32bppPBGRA,
                                     WICBitmapCacheOnLoad, bitmap.GetAddressOf())))
        return false;
    WICRect rect{0, 0, 8, 2};
    ComPtr<IWICBitmapLock> lock;
    if (FAILED(bitmap->Lock(&rect, WICBitmapLockWrite, lock.GetAddressOf()))) return false;
    UINT stride = 0;
    UINT bytes = 0;
    BYTE* data = nullptr;
    if (FAILED(lock->GetStride(&stride)) || FAILED(lock->GetDataPointer(&bytes, &data)) || !data)
        return false;
    for (UINT y = 0; y < 2; ++y) {
        for (UINT x = 0; x < 8; ++x) {
            BYTE* pixel = data + static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(x) * 4u;
            pixel[0] = 0x00;
            pixel[1] = x < 4 ? 0x00 : 0xFF;
            pixel[2] = x < 4 ? 0xFF : 0x00;
            pixel[3] = 0xFF;
        }
    }
    lock.Reset();

    ComPtr<IWICStream> stream;
    if (FAILED(factory->CreateStream(stream.GetAddressOf()))) return false;
    if (FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))) return false;
    ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.GetAddressOf())))
        return false;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> options;
    if (FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))) return false;
    if (FAILED(encoder->CreateNewFrame(frame.GetAddressOf(), options.GetAddressOf()))) return false;
    if (FAILED(frame->Initialize(nullptr))) return false;
    if (FAILED(frame->SetSize(8, 2))) return false;
    if (FAILED(frame->WriteSource(bitmap.Get(), nullptr))) return false;
    if (FAILED(frame->Commit())) return false;
    return SUCCEEDED(encoder->Commit());
}

// Writes a 2x4 depth map PNG:
//   top half    (y=0..1): opaque white (depth = 1.0, foreground)
//   bottom half (y=2..3): opaque black (depth = 0.0, anchored background)
bool WriteTopWhiteBottomBlackDepthPng(IWICImagingFactory* factory, const fs::path& path) {
    if (!factory) return false;
    ComPtr<IWICBitmap> bitmap;
    if (FAILED(factory->CreateBitmap(2, 4, GUID_WICPixelFormat32bppPBGRA,
                                     WICBitmapCacheOnLoad, bitmap.GetAddressOf())))
        return false;
    WICRect rect{0, 0, 2, 4};
    ComPtr<IWICBitmapLock> lock;
    if (FAILED(bitmap->Lock(&rect, WICBitmapLockWrite, lock.GetAddressOf()))) return false;
    UINT stride = 0;
    UINT bytes = 0;
    BYTE* data = nullptr;
    if (FAILED(lock->GetStride(&stride)) || FAILED(lock->GetDataPointer(&bytes, &data)) || !data)
        return false;
    for (UINT y = 0; y < 4; ++y) {
        const BYTE v = y < 2 ? 0xFF : 0x00;
        for (UINT x = 0; x < 2; ++x) {
            BYTE* pixel = data + static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(x) * 4u;
            pixel[0] = v;
            pixel[1] = v;
            pixel[2] = v;
            pixel[3] = 0xFF;
        }
    }
    lock.Reset();

    ComPtr<IWICStream> stream;
    if (FAILED(factory->CreateStream(stream.GetAddressOf()))) return false;
    if (FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))) return false;
    ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.GetAddressOf())))
        return false;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> options;
    if (FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))) return false;
    if (FAILED(encoder->CreateNewFrame(frame.GetAddressOf(), options.GetAddressOf()))) return false;
    if (FAILED(frame->Initialize(nullptr))) return false;
    if (FAILED(frame->SetSize(2, 4))) return false;
    if (FAILED(frame->WriteSource(bitmap.Get(), nullptr))) return false;
    if (FAILED(frame->Commit())) return false;
    return SUCCEEDED(encoder->Commit());
}

} // namespace

int wmain() {
    // Unbuffered, deliberately. The first run of this test died with 0xC0000005, and with
    // default buffering everything it had printed went down with it — the log would have
    // been empty and I would have learned nothing about where. One line per Step, flushed
    // as it happens, is what makes an access violation locatable.
    setvbuf(stdout, nullptr, _IONBF, 0);

    std::printf("D3D11 贴图 sprite 的真实渲染与回读\n");

    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool shouldUninitialize = SUCCEEDED(com);
    if (FAILED(com) && com != RPC_E_CHANGED_MODE) {
        std::printf("  [FAIL] CoInitializeEx\n");
        return 1;
    }

    std::error_code ec;
    const fs::path root = fs::temp_directory_path() /
        (L"WhaleDesK-SceneD3D11-Textured-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
         std::to_wstring(GetTickCount64()) + L".mdwall");
    fs::remove_all(root, ec);
    fs::create_directories(root / L"assets", ec);

    // A minimal one-sprite scene. `texture` is the sprite's own assetReference and there
    // is deliberately no material in the package at all — that is the case this path is
    // for (a textured sprite needs no material; see WhaleSpriteMaterialPolicy).
    //
    // scale is 0.5, not 1.0, and that is the whole point. At scale 1.0 with
    // cornerRadius 0 the sprite covers the entire surface — that is what the D2D path
    // asserts (PixelCoverage > 0.5, "整块被 brush 覆盖"). Full coverage is a *weaker*
    // assertion for this test: a renderer that filled the whole target with the texture's
    // colour would satisfy it just as well as one that drew a sprite. At 0.5 the centre
    // is the sprite and the corners are the clear colour, so "the texture was sampled"
    // and "the magenta is the sprite, not a blanket fill" can be checked separately.
    constexpr std::string_view sceneJson = R"json({
      "schema":1,"id":"scene://selftest-d3d11-textured","kind":"wallpaper","profile":"wallpaper","rootNodeId":"node://root",
      "nodes":[
        {"id":"node://root","name":"Root","parentId":"","enabled":true,"components":[]},
        {"id":"node://panel","name":"Panel","parentId":"node://root","enabled":true,"components":[
          {"id":"component://panel/transform","kind":"transform","properties":[
            {"name":"position","type":"vec2","default":[0.0,0.0]},
            {"name":"scale","type":"vec2","default":[0.5,0.5]},
            {"name":"rotation","type":"float","default":0.0},
            {"name":"opacity","type":"float","default":1.0}]},
          {"id":"component://panel/sprite","kind":"spriteRenderer","properties":[
            {"name":"opacity","type":"float","default":1.0},
            {"name":"tint","type":"color","default":[1.0,1.0,1.0,1.0]},
            {"name":"cornerRadius","type":"float","default":0.0},
            {"name":"texture","type":"assetReference","default":"asset://panel/texture"}]}
        ]}
      ],
      "assets":[{"id":"asset://panel/texture","type":"image","source":"assets/panel.png"}],
      "shaders":[],"materials":[],
      "inputs":[{"id":"input://frame/time","type":"float","default":0.0}],
      "bindings":[],"animations":[]
    })json";
    constexpr std::string_view manifestJson = R"json({
      "schema":1,"id":"com.goodloong.selftest-d3d11-textured","name":"Self Test D3D11 Textured",
      "author":"WhaleDesK","version":"1.0.0",
      "kind":"wallpaper","runtime":"scene","entry":"scene.json","parameters":"parameters.json","capabilities":[]
    })json";
    constexpr std::string_view parametersJson = R"json({"schema":1,"parameters":[]})json";

    Phase("创建 WIC 工厂并写包文件");
    ComPtr<IWICImagingFactory> wic;
    const bool wrote = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                                  IID_PPV_ARGS(wic.GetAddressOf()))) &&
        WriteTextFile(root / L"manifest.json", manifestJson) &&
        WriteTextFile(root / L"parameters.json", parametersJson) &&
        WriteTextFile(root / L"scene.json", sceneJson) &&
        WriteMagentaPng(wic.Get(), root / L"assets" / L"panel.png");
    Step(wrote, "写出含 2x2 品红 PNG 的贴图包");

    // A real window is required: the renderer builds a swap chain for the HWND it is
    // given.
    //
    // WS_VISIBLE is deliberate. A swap chain for a window that has never been shown is a
    // configuration nothing else in this repo exercises — the host creates its slots with
    // WS_CHILD | WS_VISIBLE before handing the HWND to this renderer — and Present on an
    // unshown window is exactly the kind of thing that works on one driver and not
    // another. Matching the host costs one 64x64 popup flashing on a CI desktop.
    Phase("创建测试窗口");
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = DefWindowProcW;
    wc.lpszClassName = kTestWindowClass;
    RegisterClassExW(&wc);
    const HWND window = CreateWindowExW(0, kTestWindowClass, L"", WS_POPUP | WS_VISIBLE,
                                        0, 0, static_cast<int>(kSurfaceSize),
                                        static_cast<int>(kSurfaceSize),
                                        nullptr, nullptr, wc.hInstance, nullptr);
    Step(window != nullptr, "创建 64x64 测试窗口(交换链需要真实 HWND)");

    // Present goes through DXGI, which occasionally needs the window's queue serviced
    // before it will complete. The host pumps its own loop; this test does not, so pump
    // once here rather than leave a driver-dependent failure in place.
    auto pump = [&] {
        MSG message{};
        while (PeekMessageW(&message, window, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    };
    pump();

    std::wstring error;
    Phase("renderer.Load");
    WhaleSceneD3D11Renderer renderer;
    const bool loaded = wrote && window &&
        renderer.Load(root, window, &error);
    std::printf("      Load -> %s\n", loaded ? "ok" : "失败");
    if (!loaded && !error.empty()) {
        std::printf("      %ls\n", error.c_str());
    }
    Step(loaded, "加载贴图场景(该场景一个 material 都没有)");

    Phase("renderer.Draw");
    const bool drew = loaded && renderer.Draw(1.0f, &error);
    pump();
    if (!drew && !error.empty()) std::printf("      Draw 失败: %ls\n", error.c_str());
    Step(drew, "绘制一帧");

    Phase("renderer.ReadBackPixels");
    std::vector<unsigned char> pixels;
    unsigned width = 0;
    unsigned height = 0;
    const bool read = drew && renderer.ReadBackPixels(&pixels, &width, &height, &error);
    if (!read && !error.empty()) std::printf("      %ls\n", error.c_str());
    Step(read && width > 0 && height > 0 && pixels.size() == static_cast<std::size_t>(width) * height * 4u,
         "把场景颜色目标读回 CPU(BGRA, tightly packed)");
    if (read) std::printf("      %ux%u, %zu 字节\n", width, height, pixels.size());

    // BGRA, tightly packed. Magenta is the written texture's colour; black is the shim's
    // clear colour. Two positions are checked rather than a histogram, because the two
    // questions are different: the centre asks "did the textured path run at all", the
    // corner asks "is what ran a sprite, or did something fill the whole target".
    // Bounds-checked, and the whole block below is gated on the readback having produced a
    // real buffer. Without that gate, a readback that returns true with zero dimensions
    // makes the centre/corner lookups index into an empty vector — which is an access
    // violation, and is the most likely cause of the first run's 0xC0000005.
    const bool framed = read && width > 0 && height > 0 &&
        pixels.size() == static_cast<std::size_t>(width) * height * 4u;
    auto pixelAt = [&](unsigned x, unsigned y) {
        if (x >= width || y >= height) return std::make_tuple(0u, 0u, 0u, 0u);
        const std::size_t i = (static_cast<std::size_t>(y) * width + x) * 4u;
        if (i + 3 >= pixels.size()) return std::make_tuple(0u, 0u, 0u, 0u);
        // Widened to unsigned on both branches: a tuple<unsigned char,...> and a
        // tuple<unsigned,...> in one lambda is a deduction conflict, and mingw's gate
        // caught exactly that on the first attempt.
        return std::make_tuple(static_cast<unsigned>(pixels[i + 0]),
                               static_cast<unsigned>(pixels[i + 1]),
                               static_cast<unsigned>(pixels[i + 2]),
                               static_cast<unsigned>(pixels[i + 3]));
    };
    auto isMagenta = [&](unsigned x, unsigned y) {
        const auto [b, g, r, a] = pixelAt(x, y);
        return a == 0xFF && r > 0x60 && b > 0x60 && g < 0x40;
    };
    auto isClearBlack = [&](unsigned x, unsigned y) {
        const auto [b, g, r, a] = pixelAt(x, y);
        return a == 0xFF && r == 0 && g == 0 && b == 0;
    };

    unsigned magenta = 0;
    unsigned black = 0;
    for (unsigned y = 0; framed && y < height; ++y) {
        for (unsigned x = 0; x < width; ++x) {
            if (isMagenta(x, y)) ++magenta;
            else if (isClearBlack(x, y)) ++black;
        }
    }
    std::printf("      %ux%u:品红 %u / 黑 %u(共 %u)\n", width, height, magenta, black,
                width * height);

    Step(framed && isMagenta(width / 2, height / 2),
         "中心像素是贴图的品红 —— 贴图被采样并写进了帧缓冲(这条路径真的跑了)");
    Step(framed && isClearBlack(1, 1),
         "左上角仍是清屏黑 —— 品红是 sprite,不是整块目标被填成贴图色");

    // Phase 2: the particle pass writes renderres://particle-color, so this also pins
    // ReadBackPixels to the render graph's *final* colour rather than scene-color.
    // A black solid sprite gives the D3D11 MVP backend the renderable it currently
    // requires while leaving every non-particle pixel unambiguously black.
    Phase("重载解析 comet 粒子场景");
    renderer.Reset();
    constexpr std::string_view particleSceneJson = R"json({
      "schema":1,"id":"scene://selftest-d3d11-analytic","kind":"wallpaper","profile":"wallpaper","rootNodeId":"node://root",
      "nodes":[
        {"id":"node://root","name":"Root","parentId":"","enabled":true,"components":[]},
        {"id":"node://background","name":"Background","parentId":"node://root","enabled":true,"components":[
          {"id":"component://background/transform","kind":"transform","properties":[
            {"name":"position","type":"vec2","default":[0.0,0.0]},
            {"name":"scale","type":"vec2","default":[1.0,1.0]},
            {"name":"rotation","type":"float","default":0.0},
            {"name":"opacity","type":"float","default":1.0}]},
          {"id":"component://background/sprite","kind":"spriteRenderer","properties":[
            {"name":"opacity","type":"float","default":1.0},
            {"name":"tint","type":"color","default":[1.0,1.0,1.0,1.0]},
            {"name":"cornerRadius","type":"float","default":0.0},
            {"name":"materialId","type":"string","default":"material://black"}]}
        ]}
      ],
      "assets":[],"shaders":[],
      "materials":[{"id":"material://black","model":"builtin","builtinName":"solidColor","properties":[
        {"name":"color","type":"color","default":[0.0,0.0,0.0,1.0]}
      ],"textures":[]}],
      "inputs":[{"id":"input://frame/time","type":"float","default":0.0}],
      "bindings":[],"animations":[],
      "particleEmitters":[{
        "id":"particle://selftest/comet","enabled":true,"mode":"cometTrail",
        "analyticCount":1,"analyticColor":[1.0,0.84,0.98,1.0],
        "analyticSpeed":0.10,"analyticOpacity":1.0
      }]
    })json";
    const bool wroteParticleScene = WriteTextFile(root / L"scene.json", particleSceneJson);
    Step(wroteParticleScene, "写出带 CometTrail emitter 的场景");

    error.clear();
    const bool particleLoaded = wroteParticleScene && renderer.Load(root, window, &error);
    if (!particleLoaded && !error.empty()) std::printf("      Load 失败: %ls\n", error.c_str());
    Step(particleLoaded, "加载带解析粒子的 D3D11 Scene Runtime 场景");

    Phase("绘制解析粒子帧");
    const bool particleDrew = particleLoaded && renderer.Draw(0.0f, &error);
    pump();
    if (!particleDrew && !error.empty()) std::printf("      Draw 失败: %ls\n", error.c_str());
    Step(particleDrew, "绘制包含 analytic particle pass 的一帧");

    pixels.clear();
    width = 0;
    height = 0;
    error.clear();
    const bool particleRead =
        particleDrew && renderer.ReadBackPixels(&pixels, &width, &height, &error);
    if (!particleRead && !error.empty()) std::printf("      ReadBack 失败: %ls\n", error.c_str());
    const bool particleFramed = particleRead && width > 0 && height > 0 &&
        pixels.size() == static_cast<std::size_t>(width) * height * 4u;
    Step(particleFramed, "把 particle-color 最终目标读回 CPU");

    whaledesk::content::ParticleEmitterDefinition expectedEmitter;
    expectedEmitter.id = L"particle://selftest/comet";
    expectedEmitter.mode = whaledesk::content::ParticleEmitterMode::CometTrail;
    expectedEmitter.analyticCount = 1;
    expectedEmitter.analyticColor = whaledesk::content::Color4{1.0, 0.84, 0.98, 1.0};
    expectedEmitter.analyticSpeed = 0.10;
    expectedEmitter.analyticOpacity = 1.0;
    const auto expectedSamples = whaledesk::content::EvaluateAnalyticParticleField(
        expectedEmitter, static_cast<double>(width), static_cast<double>(height), 0.0);
    Step(particleFramed && !expectedSamples.empty() && expectedSamples.front().cross,
         "共享解析场产生带 cross 标记的 comet head");

    if (particleFramed && !expectedSamples.empty()) {
        const auto& head = expectedSamples.front();
        const int cx = std::clamp(static_cast<int>(std::lround(head.x)), 0,
                                  static_cast<int>(width) - 1);
        const int cy = std::clamp(static_cast<int>(std::lround(head.y)), 0,
                                  static_cast<int>(height) - 1);

        auto greenAt = [&](int x, int y) -> unsigned {
            if (x < 0 || y < 0 || x >= static_cast<int>(width) ||
                y >= static_cast<int>(height))
                return 0;
            const auto [b, g, r, a] = pixelAt(static_cast<unsigned>(x), static_cast<unsigned>(y));
            (void)b; (void)r; (void)a;
            return g;
        };
        unsigned headGreen = 0;
        for (int y = std::max(0, cy - 2);
             y <= std::min(static_cast<int>(height) - 1, cy + 2); ++y)
            for (int x = std::max(0, cx - 2);
                 x <= std::min(static_cast<int>(width) - 1, cx + 2); ++x)
                headGreen = std::max(headGreen, greenAt(x, y));

        const double radius = std::max(head.radiusX, head.radiusY);
        const int probeY = std::clamp(
            static_cast<int>(std::lround(head.y - radius * 2.25)),
            0, static_cast<int>(height) - 1);
        unsigned crossGreen = 0;
        for (int y = std::max(0, probeY - 1);
             y <= std::min(static_cast<int>(height) - 1, probeY + 1); ++y)
            for (int x = std::max(0, cx - 1);
                 x <= std::min(static_cast<int>(width) - 1, cx + 1); ++x)
                crossGreen = std::max(crossGreen, greenAt(x, y));

        std::printf("      analytic comet centre=(%d,%d), headGreen=%u, crossGreen=%u\n",
                    cx, cy, headGreen, crossGreen);
        Step(headGreen > 32,
             "comet 椭圆真实写进 D3D11 最终颜色目标");
        Step(crossGreen > 8,
             "comet 十字在椭圆外仍有 GPU 像素");
        Step(isClearBlack(1, 1),
             "粒子之外仍是黑底 —— particle pass 是叠加而不是整屏填充");
    }

    // Phase 3: PetalFall is intentionally anisotropic. A scalar particle size
    // would turn it into a circle, which is exactly the bug this GPU-instance change
    // is meant to prevent. Use a 512px target so the legacy radii span enough physical
    // pixels for a stable readback assertion.
    Phase("把测试窗口放大到 1024x1024 并验证 PetalFall 椭圆");
    renderer.Reset();
    SetWindowPos(window, nullptr, 0, 0, 1024, 1024,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    pump();

    constexpr std::string_view petalSceneJson = R"json({
      "schema":1,"id":"scene://selftest-d3d11-petal","kind":"wallpaper","profile":"wallpaper","rootNodeId":"node://root",
      "nodes":[
        {"id":"node://root","name":"Root","parentId":"","enabled":true,"components":[]},
        {"id":"node://background","name":"Background","parentId":"node://root","enabled":true,"components":[
          {"id":"component://background/transform","kind":"transform","properties":[
            {"name":"position","type":"vec2","default":[0.0,0.0]},
            {"name":"scale","type":"vec2","default":[1.0,1.0]},
            {"name":"rotation","type":"float","default":0.0},
            {"name":"opacity","type":"float","default":1.0}]},
          {"id":"component://background/sprite","kind":"spriteRenderer","properties":[
            {"name":"opacity","type":"float","default":1.0},
            {"name":"tint","type":"color","default":[1.0,1.0,1.0,1.0]},
            {"name":"cornerRadius","type":"float","default":0.0},
            {"name":"materialId","type":"string","default":"material://black"}]}
        ]}
      ],
      "assets":[],"shaders":[],
      "materials":[{"id":"material://black","model":"builtin","builtinName":"solidColor","properties":[
        {"name":"color","type":"color","default":[0.0,0.0,0.0,1.0]}
      ],"textures":[]}],
      "inputs":[{"id":"input://frame/time","type":"float","default":0.0}],
      "bindings":[],"animations":[],
      "particleEmitters":[{
        "id":"particle://selftest/petal","enabled":true,"mode":"petalFall",
        "analyticCount":1,"analyticColor":[0.2,1.0,0.2,1.0],
        "analyticOpacity":1.0
      }]
    })json";
    const bool wrotePetalScene = WriteTextFile(root / L"scene.json", petalSceneJson);
    Step(wrotePetalScene, "写出带 PetalFall emitter 的场景");

    error.clear();
    const bool petalLoaded = wrotePetalScene && renderer.Load(root, window, &error);
    if (!petalLoaded && !error.empty()) std::printf("      Load 失败: %ls\n", error.c_str());
    Step(petalLoaded, "加载 PetalFall D3D11 场景");

    const bool petalDrew = petalLoaded && renderer.Draw(0.0f, &error);
    pump();
    if (!petalDrew && !error.empty()) std::printf("      Draw 失败: %ls\n", error.c_str());
    Step(petalDrew, "绘制 PetalFall 一帧");

    pixels.clear();
    width = 0;
    height = 0;
    error.clear();
    const bool petalRead =
        petalDrew && renderer.ReadBackPixels(&pixels, &width, &height, &error);
    if (!petalRead && !error.empty()) std::printf("      ReadBack 失败: %ls\n", error.c_str());
    const bool petalFramed = petalRead && width > 0 && height > 0 &&
        pixels.size() == static_cast<std::size_t>(width) * height * 4u;
    Step(petalFramed, "把 PetalFall 最终颜色目标读回 CPU");

    whaledesk::content::ParticleEmitterDefinition petalEmitter;
    petalEmitter.id = L"particle://selftest/petal";
    petalEmitter.mode = whaledesk::content::ParticleEmitterMode::PetalFall;
    petalEmitter.analyticCount = 1;
    petalEmitter.analyticColor = whaledesk::content::Color4{0.2, 1.0, 0.2, 1.0};
    petalEmitter.analyticOpacity = 1.0;
    const auto petalSamples = whaledesk::content::EvaluateAnalyticParticleField(
        petalEmitter, static_cast<double>(width), static_cast<double>(height), 0.0);
    Step(petalFramed && !petalSamples.empty(), "共享解析场产生 PetalFall sample");

    if (petalFramed && !petalSamples.empty()) {
        const auto& petal = petalSamples.front();
        const int cx = std::clamp(static_cast<int>(std::lround(petal.x)), 0,
                                  static_cast<int>(width) - 1);
        const int cy = std::clamp(static_cast<int>(std::lround(petal.y)), 0,
                                  static_cast<int>(height) - 1);

        int minX = static_cast<int>(width);
        int minY = static_cast<int>(height);
        int maxX = -1;
        int maxY = -1;
        const int scan = 16;
        for (int y = std::max(0, cy - scan);
             y <= std::min(static_cast<int>(height) - 1, cy + scan); ++y) {
            for (int x = std::max(0, cx - scan);
                 x <= std::min(static_cast<int>(width) - 1, cx + scan); ++x) {
                const auto [b, g, r, a] =
                    pixelAt(static_cast<unsigned>(x), static_cast<unsigned>(y));
                (void)b; (void)r;
                // Background is exactly black; the green petal has a very large
                // green-to-background margin, so a small threshold keeps antialiasing
                // edge pixels while excluding the clear.
                if (a > 0 && g > 5) {
                    minX = std::min(minX, x);
                    minY = std::min(minY, y);
                    maxX = std::max(maxX, x);
                    maxY = std::max(maxY, y);
                }
            }
        }
        const int litWidth = maxX >= minX ? maxX - minX + 1 : 0;
        const int litHeight = maxY >= minY ? maxY - minY + 1 : 0;
        std::printf(
            "      petal centre=(%d,%d), expected radii=(%.3f,%.3f), lit=%dx%d\n",
            cx, cy, petal.radiusX, petal.radiusY, litWidth, litHeight);
        Step(litWidth > 0 && litHeight > 0,
             "PetalFall 椭圆真实写进 D3D11 最终颜色目标");
        Step(litHeight > litWidth,
             "PetalFall GPU 像素保持 radiusY > radiusX 的椭圆比例");
        Step(isClearBlack(1, 1),
             "PetalFall 之外仍是黑底");
    }

    // Phase 4 (WE-A1): multi-sprite layering, mixed solidColor + textured sprites, and
    // disabled-ancestor hiding in one 64x64 frame:
    //   Layer 0: full-screen solid green (background)
    //   Layer 1: disabled group + enabled full-screen red child (must NOT draw)
    //   Layer 2: 0.5x textured magenta sprite (middle ring)
    //   Layer 3: 0.25x solid cyan sprite (center)
    Phase("恢复 64x64 窗口并验证 D3D11 多精灵分层渲染(WE-A1)");
    renderer.Reset();
    SetWindowPos(window, nullptr, 0, 0, static_cast<int>(kSurfaceSize), static_cast<int>(kSurfaceSize),
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    pump();

    constexpr std::string_view multiSpriteSceneJson = R"json({
      "schema":1,"id":"scene://selftest-d3d11-multisprite","kind":"wallpaper","profile":"wallpaper","rootNodeId":"node://root",
      "nodes":[
        {"id":"node://root","name":"Root","parentId":"","enabled":true,"components":[]},
        {"id":"node://bg","name":"Background","parentId":"node://root","enabled":true,"components":[
          {"id":"component://bg/transform","kind":"transform","properties":[
            {"name":"position","type":"vec2","default":[0.0,0.0]},
            {"name":"scale","type":"vec2","default":[1.0,1.0]},
            {"name":"rotation","type":"float","default":0.0},
            {"name":"opacity","type":"float","default":1.0}]},
          {"id":"component://bg/sprite","kind":"spriteRenderer","properties":[
            {"name":"opacity","type":"float","default":1.0},
            {"name":"tint","type":"color","default":[1.0,1.0,1.0,1.0]},
            {"name":"materialId","type":"string","default":"material://green"}]}
        ]},
        {"id":"node://hidden-group","name":"HiddenGroup","parentId":"node://root","enabled":false,"components":[]},
        {"id":"node://hidden-child","name":"HiddenChild","parentId":"node://hidden-group","enabled":true,"components":[
          {"id":"component://hidden/transform","kind":"transform","properties":[
            {"name":"position","type":"vec2","default":[0.0,0.0]},
            {"name":"scale","type":"vec2","default":[1.0,1.0]},
            {"name":"rotation","type":"float","default":0.0},
            {"name":"opacity","type":"float","default":1.0}]},
          {"id":"component://hidden/sprite","kind":"spriteRenderer","properties":[
            {"name":"opacity","type":"float","default":1.0},
            {"name":"tint","type":"color","default":[1.0,1.0,1.0,1.0]},
            {"name":"materialId","type":"string","default":"material://red"}]}
        ]},
        {"id":"node://mid","name":"MidTextured","parentId":"node://root","enabled":true,"components":[
          {"id":"component://mid/transform","kind":"transform","properties":[
            {"name":"position","type":"vec2","default":[0.0,0.0]},
            {"name":"scale","type":"vec2","default":[0.5,0.5]},
            {"name":"rotation","type":"float","default":0.0},
            {"name":"opacity","type":"float","default":1.0}]},
          {"id":"component://mid/sprite","kind":"spriteRenderer","properties":[
            {"name":"opacity","type":"float","default":1.0},
            {"name":"tint","type":"color","default":[1.0,1.0,1.0,1.0]},
            {"name":"texture","type":"assetReference","default":"asset://panel/texture"}]}
        ]},
        {"id":"node://top","name":"TopCyan","parentId":"node://root","enabled":true,"components":[
          {"id":"component://top/transform","kind":"transform","properties":[
            {"name":"position","type":"vec2","default":[0.0,0.0]},
            {"name":"scale","type":"vec2","default":[0.25,0.25]},
            {"name":"rotation","type":"float","default":0.0},
            {"name":"opacity","type":"float","default":1.0}]},
          {"id":"component://top/sprite","kind":"spriteRenderer","properties":[
            {"name":"opacity","type":"float","default":1.0},
            {"name":"tint","type":"color","default":[1.0,1.0,1.0,1.0]},
            {"name":"materialId","type":"string","default":"material://cyan"}]}
        ]}
      ],
      "assets":[{"id":"asset://panel/texture","type":"image","source":"assets/panel.png"}],
      "shaders":[],
      "materials":[
        {"id":"material://green","model":"builtin","builtinName":"solidColor","properties":[
          {"name":"color","type":"color","default":[0.0,0.75,0.0,1.0]}],"textures":[]},
        {"id":"material://red","model":"builtin","builtinName":"solidColor","properties":[
          {"name":"color","type":"color","default":[1.0,0.0,0.0,1.0]}],"textures":[]},
        {"id":"material://cyan","model":"builtin","builtinName":"solidColor","properties":[
          {"name":"color","type":"color","default":[0.0,0.9,0.9,1.0]}],"textures":[]}
      ],
      "inputs":[{"id":"input://frame/time","type":"float","default":0.0}],
      "bindings":[],"animations":[]
    })json";

    const bool wroteMultiScene = WriteTextFile(root / L"scene.json", multiSpriteSceneJson);
    Step(wroteMultiScene, "写出 3 层可见 + 1 层禁用子树的多精灵混合场景");

    error.clear();
    const bool multiLoaded = wroteMultiScene && renderer.Load(root, window, &error);
    if (!multiLoaded && !error.empty()) std::printf("      Load 失败: %ls\n", error.c_str());
    Step(multiLoaded, "加载多精灵 D3D11 场景(solidColor + textured 共存)");

    const bool multiDrew = multiLoaded && renderer.Draw(0.0f, &error);
    pump();
    if (!multiDrew && !error.empty()) std::printf("      Draw 失败: %ls\n", error.c_str());
    Step(multiDrew, "绘制多精灵一帧");

    pixels.clear();
    width = 0;
    height = 0;
    error.clear();
    const bool multiRead = multiDrew && renderer.ReadBackPixels(&pixels, &width, &height, &error);
    if (!multiRead && !error.empty()) std::printf("      ReadBack 失败: %ls\n", error.c_str());
    const bool multiFramed = multiRead && width == kSurfaceSize && height == kSurfaceSize &&
        pixels.size() == static_cast<std::size_t>(width) * height * 4u;
    Step(multiFramed, "把 64x64 多精灵场景读回 CPU");

    if (multiFramed) {
        const auto [bgB, bgG, bgR, bgA] = pixelAt(2, 2);
        const auto [midB, midG, midR, midA] = pixelAt(20, 32);
        const auto [topB, topG, topR, topA] = pixelAt(32, 32);
        unsigned leakedRed = 0;
        for (unsigned y = 0; y < height; ++y) {
            for (unsigned x = 0; x < width; ++x) {
                const auto [b, g, r, a] = pixelAt(x, y);
                if (a == 0xFF && r > 0xC0 && g < 0x20 && b < 0x20) ++leakedRed;
            }
        }
        std::printf("      corner=(%u,%u,%u) mid=(%u,%u,%u) center=(%u,%u,%u) leakedRed=%u\n",
                    bgR, bgG, bgB, midR, midG, midB, topR, topG, topB, leakedRed);
        Step(bgA == 0xFF && bgG > 150 && bgR < 20 && bgB < 20,
             "角点 (2,2) 为底层纯绿 —— 第 0 层 solidColor 正确绘制");
        Step(midA == 0xFF && midR > 0x60 && midB > 0x60 && midG < 0x40,
             "中环 (20,32) 为第 2 层贴图品红 —— textured 精灵覆盖在底层之上");
        Step(topA == 0xFF && topG > 180 && topB > 180 && topR < 20,
             "中心 (32,32) 为第 3 层纯青 —— 多精灵严格按后画覆前画顺序合成");
        Step(leakedRed == 0,
             "全帧无纯红像素 —— 禁用父节点隐藏了启用子节点");
    }

    // Phase 5 (WE-A2): D3D11 blendMode pixel readback across 4 quadrants on 64x64:
    //   Background: full-screen solid gray (0.5, 0.5, 0.5, 1.0) -> (128, 128, 128)
    //   TL (-16,-16 -> px 16,16): additive (0.4, 0.2, 0.0, 1.0) -> (0.9, 0.7, 0.5)
    //   TR (+16,-16 -> px 48,16): multiply (0.5, 1.0, 0.0, 1.0) -> (0.25, 0.5, 0.0)
    //   BL (-16,+16 -> px 16,48): screen   (0.5, 0.5, 0.0, 1.0) -> (0.75, 0.75, 0.5)
    //   BR (+16,+16 -> px 48,48): multiply white (1.0, 1.0, 1.0) @ opacity 0.5 -> stays (0.5, 0.5, 0.5)
    Phase("验证 D3D11 四种图层混合模式像素合成(WE-A2)");
    renderer.Reset();
    constexpr std::string_view blendSceneJson = R"json({
      "schema":1,"id":"scene://selftest-d3d11-blendmodes","kind":"wallpaper","profile":"wallpaper","rootNodeId":"node://root",
      "nodes":[
        {"id":"node://root","name":"Root","parentId":"","enabled":true,"components":[]},
        {"id":"node://bg","name":"Bg","parentId":"node://root","enabled":true,"components":[
          {"id":"component://bg/transform","kind":"transform","properties":[
            {"name":"position","type":"vec2","default":[0.0,0.0]},
            {"name":"scale","type":"vec2","default":[1.0,1.0]},
            {"name":"rotation","type":"float","default":0.0},
            {"name":"opacity","type":"float","default":1.0}]},
          {"id":"component://bg/sprite","kind":"spriteRenderer","properties":[
            {"name":"opacity","type":"float","default":1.0},
            {"name":"tint","type":"color","default":[0.5,0.5,0.5,1.0]},
            {"name":"blendMode","type":"string","default":"normal"},
            {"name":"materialId","type":"string","default":"material://white"}]}
        ]},
        {"id":"node://add","name":"Additive","parentId":"node://root","enabled":true,"components":[
          {"id":"component://add/transform","kind":"transform","properties":[
            {"name":"position","type":"vec2","default":[-16.0,-16.0]},
            {"name":"scale","type":"vec2","default":[0.25,0.25]},
            {"name":"rotation","type":"float","default":0.0},
            {"name":"opacity","type":"float","default":1.0}]},
          {"id":"component://add/sprite","kind":"spriteRenderer","properties":[
            {"name":"opacity","type":"float","default":1.0},
            {"name":"tint","type":"color","default":[0.4,0.2,0.0,1.0]},
            {"name":"blendMode","type":"string","default":"additive"},
            {"name":"materialId","type":"string","default":"material://white"}]}
        ]},
        {"id":"node://mul","name":"Multiply","parentId":"node://root","enabled":true,"components":[
          {"id":"component://mul/transform","kind":"transform","properties":[
            {"name":"position","type":"vec2","default":[16.0,-16.0]},
            {"name":"scale","type":"vec2","default":[0.25,0.25]},
            {"name":"rotation","type":"float","default":0.0},
            {"name":"opacity","type":"float","default":1.0}]},
          {"id":"component://mul/sprite","kind":"spriteRenderer","properties":[
            {"name":"opacity","type":"float","default":1.0},
            {"name":"tint","type":"color","default":[0.5,1.0,0.0,1.0]},
            {"name":"blendMode","type":"string","default":"multiply"},
            {"name":"materialId","type":"string","default":"material://white"}]}
        ]},
        {"id":"node://scr","name":"Screen","parentId":"node://root","enabled":true,"components":[
          {"id":"component://scr/transform","kind":"transform","properties":[
            {"name":"position","type":"vec2","default":[-16.0,16.0]},
            {"name":"scale","type":"vec2","default":[0.25,0.25]},
            {"name":"rotation","type":"float","default":0.0},
            {"name":"opacity","type":"float","default":1.0}]},
          {"id":"component://scr/sprite","kind":"spriteRenderer","properties":[
            {"name":"opacity","type":"float","default":1.0},
            {"name":"tint","type":"color","default":[0.5,0.5,0.0,1.0]},
            {"name":"blendMode","type":"string","default":"screen"},
            {"name":"materialId","type":"string","default":"material://white"}]}
        ]},
        {"id":"node://mul-half","name":"MultiplyHalfWhite","parentId":"node://root","enabled":true,"components":[
          {"id":"component://mul-half/transform","kind":"transform","properties":[
            {"name":"position","type":"vec2","default":[16.0,16.0]},
            {"name":"scale","type":"vec2","default":[0.25,0.25]},
            {"name":"rotation","type":"float","default":0.0},
            {"name":"opacity","type":"float","default":1.0}]},
          {"id":"component://mul-half/sprite","kind":"spriteRenderer","properties":[
            {"name":"opacity","type":"float","default":0.5},
            {"name":"tint","type":"color","default":[1.0,1.0,1.0,1.0]},
            {"name":"blendMode","type":"string","default":"multiply"},
            {"name":"materialId","type":"string","default":"material://white"}]}
        ]}
      ],
      "assets":[],"shaders":[],
      "materials":[{"id":"material://white","model":"builtin","builtinName":"solidColor","properties":[
        {"name":"color","type":"color","default":[1.0,1.0,1.0,1.0]}],"textures":[]}],
      "inputs":[{"id":"input://frame/time","type":"float","default":0.0}],
      "bindings":[],"animations":[]
    })json";

    const bool wroteBlendScene = WriteTextFile(root / L"scene.json", blendSceneJson);
    Step(wroteBlendScene, "写出含 normal/additive/multiply/screen 的混合模式场景");

    error.clear();
    const bool blendLoaded = wroteBlendScene && renderer.Load(root, window, &error);
    if (!blendLoaded && !error.empty()) std::printf("      Load 失败: %ls\n", error.c_str());
    Step(blendLoaded, "加载混合模式 D3D11 场景");

    const bool blendDrew = blendLoaded && renderer.Draw(0.0f, &error);
    pump();
    if (!blendDrew && !error.empty()) std::printf("      Draw 失败: %ls\n", error.c_str());
    Step(blendDrew, "绘制混合模式一帧");

    pixels.clear();
    width = 0;
    height = 0;
    error.clear();
    const bool blendRead = blendDrew && renderer.ReadBackPixels(&pixels, &width, &height, &error);
    if (!blendRead && !error.empty()) std::printf("      ReadBack 失败: %ls\n", error.c_str());
    const bool blendFramed = blendRead && width == kSurfaceSize && height == kSurfaceSize &&
        pixels.size() == static_cast<std::size_t>(width) * height * 4u;
    Step(blendFramed, "把 64x64 混合模式帧读回 CPU");

    if (blendFramed) {
        auto nearByte = [](unsigned actual, unsigned expected) {
            return actual + 6u >= expected && expected + 6u >= actual;
        };
        const auto [cB, cG, cR, cA] = pixelAt(32, 32);
        const auto [aB, aG, aR, aA] = pixelAt(16, 16);
        const auto [mB, mG, mR, mA] = pixelAt(48, 16);
        const auto [sB, sG, sR, sA] = pixelAt(16, 48);
        const auto [hB, hG, hR, hA] = pixelAt(48, 48);
        std::printf("      bg=(%u,%u,%u) add=(%u,%u,%u) mul=(%u,%u,%u) scr=(%u,%u,%u) mulHalfW=(%u,%u,%u)\n",
                    cR, cG, cB, aR, aG, aB, mR, mG, mB, sR, sG, sB, hR, hG, hB);
        Step(cA == 0xFF && nearByte(cR, 128) && nearByte(cG, 128) && nearByte(cB, 128),
             "中心 (32,32) 为底色灰 (128,128,128)");
        Step(aA == 0xFF && nearByte(aR, 230) && nearByte(aG, 179) && nearByte(aB, 128),
             "左上 (16,16) additive 合成符合 (0.9, 0.7, 0.5)");
        Step(mA == 0xFF && nearByte(mR, 64) && nearByte(mG, 128) && nearByte(mB, 0),
             "右上 (48,16) multiply 合成符合 (0.25, 0.5, 0.0)");
        Step(sA == 0xFF && nearByte(sR, 191) && nearByte(sG, 191) && nearByte(sB, 128),
             "左下 (16,48) screen 合成符合 (0.75, 0.75, 0.5)");
        Step(hA == 0xFF && nearByte(hR, 128) && nearByte(hG, 128) && nearByte(hB, 128),
             "右下 (48,48) 50% 透明白片 multiply 保持原底色(预乘生效，无过曝)");
    }

    // Phase 6 (WE-A3): maskTexture (t1) + D3D11 clipRect ScissorRect in one 64x64 frame:
    //   Layer 0: full-screen solid blue (0, 0, 1)
    //   Layer 1: full-screen solid red  (1, 0, 0) with 3-step mask PNG (black/gray/white)
    //            AND clipRect [0, 0, 1, 0.5] (top half only!)
    //   Layer 2: off-canvas clipped yellow sprite (clipRect [2, 0, 0.5, 0.5]) -> skipped
    //   Layer 3: unclipped green sprite at bottom-left (-16, +16 -> px 16,48)
    //            -> proves scissor state resets cleanly after Layer 1!
    Phase("验证 D3D11 图层遮罩(t1)与 clipRect Scissor 裁切(WE-A3)");
    renderer.Reset();
    const bool wroteMaskPng = WriteThreeStepMaskPng(wic.Get(), root / L"assets" / L"mask.png");
    Step(wroteMaskPng, "写出 8x2 三阶灰度遮罩 PNG");

    constexpr std::string_view maskClipSceneJson = R"json({
      "schema":1,"id":"scene://selftest-d3d11-mask-clip","kind":"wallpaper","profile":"wallpaper","rootNodeId":"node://root",
      "nodes":[
        {"id":"node://root","name":"Root","parentId":"","enabled":true,"components":[]},
        {"id":"node://bg","name":"BgBlue","parentId":"node://root","enabled":true,"components":[
          {"id":"component://bg/transform","kind":"transform","properties":[
            {"name":"position","type":"vec2","default":[0.0,0.0]},
            {"name":"scale","type":"vec2","default":[1.0,1.0]},
            {"name":"rotation","type":"float","default":0.0},
            {"name":"opacity","type":"float","default":1.0}]},
          {"id":"component://bg/sprite","kind":"spriteRenderer","properties":[
            {"name":"opacity","type":"float","default":1.0},
            {"name":"tint","type":"color","default":[0.0,0.0,1.0,1.0]},
            {"name":"materialId","type":"string","default":"material://white"}]}
        ]},
        {"id":"node://masked","name":"MaskedRedTopHalf","parentId":"node://root","enabled":true,"components":[
          {"id":"component://masked/transform","kind":"transform","properties":[
            {"name":"position","type":"vec2","default":[0.0,0.0]},
            {"name":"scale","type":"vec2","default":[1.0,1.0]},
            {"name":"rotation","type":"float","default":0.0},
            {"name":"opacity","type":"float","default":1.0},
            {"name":"clipRect","type":"vec4","default":[0.0,0.0,1.0,0.5]}]},
          {"id":"component://masked/sprite","kind":"spriteRenderer","properties":[
            {"name":"opacity","type":"float","default":1.0},
            {"name":"tint","type":"color","default":[1.0,0.0,0.0,1.0]},
            {"name":"maskTexture","type":"assetReference","default":"asset://mask/grad"},
            {"name":"maskChannel","type":"string","default":"luma"},
            {"name":"materialId","type":"string","default":"material://white"}]}
        ]},
        {"id":"node://clipped-out","name":"ClippedOutYellow","parentId":"node://root","enabled":true,"components":[
          {"id":"component://clipped-out/transform","kind":"transform","properties":[
            {"name":"position","type":"vec2","default":[0.0,0.0]},
            {"name":"scale","type":"vec2","default":[1.0,1.0]},
            {"name":"rotation","type":"float","default":0.0},
            {"name":"opacity","type":"float","default":1.0},
            {"name":"clipRect","type":"vec4","default":[2.0,0.0,0.5,0.5]}]},
          {"id":"component://clipped-out/sprite","kind":"spriteRenderer","properties":[
            {"name":"opacity","type":"float","default":1.0},
            {"name":"tint","type":"color","default":[1.0,1.0,0.0,1.0]},
            {"name":"materialId","type":"string","default":"material://white"}]}
        ]},
        {"id":"node://after-clip","name":"UnclippedGreenBottomLeft","parentId":"node://root","enabled":true,"components":[
          {"id":"component://after-clip/transform","kind":"transform","properties":[
            {"name":"position","type":"vec2","default":[-16.0,16.0]},
            {"name":"scale","type":"vec2","default":[0.25,0.25]},
            {"name":"rotation","type":"float","default":0.0},
            {"name":"opacity","type":"float","default":1.0}]},
          {"id":"component://after-clip/sprite","kind":"spriteRenderer","properties":[
            {"name":"opacity","type":"float","default":1.0},
            {"name":"tint","type":"color","default":[0.0,1.0,0.0,1.0]},
            {"name":"materialId","type":"string","default":"material://white"}]}
        ]}
      ],
      "assets":[{"id":"asset://mask/grad","type":"image","source":"assets/mask.png"}],
      "shaders":[],
      "materials":[{"id":"material://white","model":"builtin","builtinName":"solidColor","properties":[
        {"name":"color","type":"color","default":[1.0,1.0,1.0,1.0]}],"textures":[]}],
      "inputs":[{"id":"input://frame/time","type":"float","default":0.0}],
      "bindings":[],"animations":[]
    })json";

    const bool wroteMaskScene = wroteMaskPng && WriteTextFile(root / L"scene.json", maskClipSceneJson);
    Step(wroteMaskScene, "写出带遮罩与 clipRect 裁切的 D3D11 场景");

    error.clear();
    const bool maskLoaded = wroteMaskScene && renderer.Load(root, window, &error);
    if (!maskLoaded && !error.empty()) std::printf("      Load 失败: %ls\n", error.c_str());
    Step(maskLoaded, "加载遮罩与裁切 D3D11 场景");

    const bool maskDrew = maskLoaded && renderer.Draw(0.0f, &error);
    pump();
    if (!maskDrew && !error.empty()) std::printf("      Draw 失败: %ls\n", error.c_str());
    Step(maskDrew, "绘制遮罩与裁切一帧");

    pixels.clear();
    width = 0;
    height = 0;
    error.clear();
    const bool maskRead = maskDrew && renderer.ReadBackPixels(&pixels, &width, &height, &error);
    if (!maskRead && !error.empty()) std::printf("      ReadBack 失败: %ls\n", error.c_str());
    const bool maskFramed = maskRead && width == kSurfaceSize && height == kSurfaceSize &&
        pixels.size() == static_cast<std::size_t>(width) * height * 4u;
    Step(maskFramed, "把 64x64 遮罩与裁切帧读回 CPU");

    if (maskFramed) {
        const auto [m0B, m0G, m0R, m0A] = pixelAt(6, 16);
        const auto [m5B, m5G, m5R, m5A] = pixelAt(24, 16);
        const auto [m1B, m1G, m1R, m1A] = pixelAt(52, 16);
        const auto [cbB, cbG, cbR, cbA] = pixelAt(52, 48);
        const auto [ugB, ugG, ugR, ugA] = pixelAt(16, 48);
        std::printf(
            "      maskBlack=(%u,%u,%u) maskGray=(%u,%u,%u) maskWhite=(%u,%u,%u) clippedBot=(%u,%u,%u) unclippedGreen=(%u,%u,%u)\n",
            m0R, m0G, m0B, m5R, m5G, m5B, m1R, m1G, m1B, cbR, cbG, cbB, ugR, ugG, ugB);
        Step(m0A == 0xFF && m0R < 15 && m0G < 15 && m0B > 240,
             "遮罩黑区 (6,16) 完全透出底层纯蓝");
        Step(m5A == 0xFF && m5R > 100 && m5R < 155 && m5B > 100 && m5B < 155 && m5G < 15,
             "遮罩 50% 灰区 (24,16) 红蓝半透明混合");
        Step(m1A == 0xFF && m1R > 240 && m1G < 15 && m1B < 15,
             "遮罩白区 (52,16) 全显红层");
        Step(cbA == 0xFF && cbR < 15 && cbG < 15 && cbB > 240,
             "下半幅 (52,48) 虽处遮罩白区但被 clipRect 裁掉，露出底层纯蓝");
        Step(ugA == 0xFF && ugG > 240 && ugR < 15 && ugB < 15,
             "后续无 clipRect 的绿块 (16,48) 正常绘制 —— Scissor 状态已还原");
    }

    // Phase 7 (WE-A4): D3D11 TextRenderer node transform + alignment + bundled asset.font
    // loading via DirectWrite private font collection, plus corrupt font rejection.
    Phase("验证 D3D11 文字节点变换与包内 asset.font 加载(WE-A4)");
    renderer.Reset();

    fs::path bundledFontDst = root / L"assets" / L"bundled.ttf";
    bool copiedSystemFont = false;
    {
        wchar_t winDir[MAX_PATH]{};
        const UINT len = GetWindowsDirectoryW(winDir, MAX_PATH);
        if (len > 0 && len < MAX_PATH) {
            const fs::path fontsDir = fs::path(winDir) / L"Fonts";
            const wchar_t* candidates[4] = {L"segoeui.ttf", L"arial.ttf", L"consola.ttf", L"tahoma.ttf"};
            for (const wchar_t* candidate : candidates) {
                const fs::path src = fontsDir / candidate;
                std::error_code copyEc;
                if (fs::is_regular_file(src, copyEc) &&
                    fs::copy_file(src, bundledFontDst, fs::copy_options::overwrite_existing, copyEc)) {
                    copiedSystemFont = true;
                    break;
                }
            }
        }
    }
    Step(copiedSystemFont, "准备测试包内 TrueType 字体文件(assets/bundled.ttf)");

    constexpr std::string_view textFontSceneJson = R"json({
      "schema":1,"id":"scene://selftest-d3d11-text-font","kind":"wallpaper","profile":"wallpaper","rootNodeId":"node://root",
      "nodes":[
        {"id":"node://root","name":"Root","parentId":"","enabled":true,"components":[]},
        {"id":"node://bg","name":"BgBlack","parentId":"node://root","enabled":true,"components":[
          {"id":"component://bg/transform","kind":"transform","properties":[
            {"name":"position","type":"vec2","default":[0.0,0.0]},
            {"name":"scale","type":"vec2","default":[1.0,1.0]},
            {"name":"rotation","type":"float","default":0.0},
            {"name":"opacity","type":"float","default":1.0}]},
          {"id":"component://bg/sprite","kind":"spriteRenderer","properties":[
            {"name":"opacity","type":"float","default":1.0},
            {"name":"tint","type":"color","default":[0.0,0.0,0.0,1.0]},
            {"name":"materialId","type":"string","default":"material://black"}]}
        ]},
        {"id":"node://label","name":"BottomLabel","parentId":"node://root","enabled":true,"components":[
          {"id":"component://label/transform","kind":"transform","properties":[
            {"name":"position","type":"vec2","default":[0.0,32.0]},
            {"name":"scale","type":"vec2","default":[1.0,1.0]},
            {"name":"rotation","type":"float","default":0.0},
            {"name":"opacity","type":"float","default":1.0}]},
          {"id":"component://label/text","kind":"textRenderer","properties":[
            {"name":"value","type":"string","default":"MMM"},
            {"name":"fontSize","type":"float","default":26.0},
            {"name":"fontWeight","type":"int","default":700},
            {"name":"align","type":"string","default":"center"},
            {"name":"verticalAlign","type":"string","default":"top"},
            {"name":"color","type":"color","default":[0.0,1.0,0.0,1.0]},
            {"name":"opacity","type":"float","default":1.0},
            {"name":"fontAsset","type":"assetReference","default":"asset://font/bundled"}]}
        ]}
      ],
      "assets":[{"id":"asset://font/bundled","type":"font","source":"assets/bundled.ttf"}],
      "shaders":[],
      "materials":[{"id":"material://black","model":"builtin","builtinName":"solidColor","properties":[
        {"name":"color","type":"color","default":[0.0,0.0,0.0,1.0]}],"textures":[]}],
      "inputs":[{"id":"input://frame/time","type":"float","default":0.0}],
      "bindings":[],"animations":[]
    })json";

    const bool wroteTextScene = copiedSystemFont && WriteTextFile(root / L"scene.json", textFontSceneJson);
    Step(wroteTextScene, "写出带 position=[0,32] 与 fontAsset 的文字场景");

    error.clear();
    const bool textLoaded = wroteTextScene && renderer.Load(root, window, &error);
    if (!textLoaded && !error.empty()) std::printf("      Load 失败: %ls\n", error.c_str());
    Step(textLoaded, "加载带包内 asset.font 的 D3D11 场景");

    const bool textDrew = textLoaded && renderer.Draw(0.0f, &error);
    pump();
    if (!textDrew && !error.empty()) std::printf("      Draw 失败: %ls\n", error.c_str());
    Step(textDrew, "绘制 D3D11 文字叠加帧");

    pixels.clear();
    width = 0;
    height = 0;
    error.clear();
    const bool textRead = textDrew && renderer.ReadBackPixels(&pixels, &width, &height, &error);
    if (!textRead && !error.empty()) std::printf("      ReadBack 失败: %ls\n", error.c_str());
    const bool textFramed = textRead && width == kSurfaceSize && height == kSurfaceSize &&
        pixels.size() == static_cast<std::size_t>(width) * height * 4u;
    Step(textFramed, "把含 D3D11 文字叠加的最终目标读回 CPU");

    if (textFramed) {
        unsigned topGreen = 0;
        unsigned bottomGreen = 0;
        for (unsigned y = 0; y < height; ++y) {
            for (unsigned x = 0; x < width; ++x) {
                const auto [b, g, r, a] = pixelAt(x, y);
                (void)b; (void)r;
                if (a == 0xFF && g > 64) {
                    if (y < 28u) ++topGreen;
                    else if (y >= 32u) ++bottomGreen;
                }
            }
        }
        std::printf("      text green pixels: topHalf=%u bottomHalf=%u\n", topGreen, bottomGreen);
        Step(topGreen == 0,
             "上半幅 (y<28) 无文字像素 —— 节点 Transform position=[0,32] 生效(非硬编码左上角)");
        Step(bottomGreen > 15,
             "下半幅 (y>=32) 出现包内字体渲染的绿色文字像素");
    }

    // Corrupt font file must fail fast with a clear diagnostic during Load.
    renderer.Reset();
    const bool wroteCorruptFont = WriteTextFile(bundledFontDst, "NOT_A_REAL_FONT_HEADER");
    error.clear();
    const bool corruptLoaded = wroteCorruptFont && renderer.Load(root, window, &error);
    Step(wroteCorruptFont && !corruptLoaded && !error.empty(),
         "损坏的字体资产在 Load 期被明确拒绝并给出诊断错误");

    // Phase 8 (WE-B1/B2): Textured spritesheet additive particle rendering in D3D11.
    //   Background: dark blue (0, 0, 0.5) -> (0, 0, 128)
    //   Emitter: 1 particle at (32, 32), size=24, 2x1 spritesheet (frame 0=red, frame 1=green),
    //            spriteFps=4.0, blendMode="additive".
    //   t=0.0  -> dt=0 (no spawn)
    //   t=0.25 -> dt=0.25 -> spawns particle at age=0 (frame 0 RED) + blue bg -> magenta (R>200, G<20, B>100)
    //   t=0.50 -> dt=0.25 -> particle ages to 0.25s (frame 1 GREEN) + blue bg -> cyan (R<20, G>200, B>100)
    Phase("验证 D3D11 纹理序列帧加法粒子与帧切换(WE-B1/B2)");
    renderer.Reset();
    const bool wroteParticleSheet = WriteTwoFrameParticleSheetPng(
        wic.Get(), root / L"assets" / L"particle_sheet.png");
    Step(wroteParticleSheet, "写出 8x2 双帧红/绿粒子序列帧 PNG");

    constexpr std::string_view particleSheetSceneJson = R"json({
      "schema":1,"id":"scene://selftest-d3d11-particle-sheet","kind":"wallpaper","profile":"wallpaper","rootNodeId":"node://root",
      "nodes":[
        {"id":"node://root","name":"Root","parentId":"","enabled":true,"components":[]},
        {"id":"node://bg","name":"BgBlue","parentId":"node://root","enabled":true,"components":[
          {"id":"component://bg/transform","kind":"transform","properties":[
            {"name":"position","type":"vec2","default":[0.0,0.0]},
            {"name":"scale","type":"vec2","default":[1.0,1.0]},
            {"name":"rotation","type":"float","default":0.0},
            {"name":"opacity","type":"float","default":1.0}]},
          {"id":"component://bg/sprite","kind":"spriteRenderer","properties":[
            {"name":"opacity","type":"float","default":1.0},
            {"name":"tint","type":"color","default":[0.0,0.0,0.5,1.0]},
            {"name":"materialId","type":"string","default":"material://white"}]}
        ]}
      ],
      "assets":[{"id":"asset://particle/sheet","type":"image","source":"assets/particle_sheet.png"}],
      "shaders":[],
      "materials":[{"id":"material://white","model":"builtin","builtinName":"solidColor","properties":[
        {"name":"color","type":"color","default":[1.0,1.0,1.0,1.0]}],"textures":[]}],
      "inputs":[{"id":"input://frame/time","type":"float","default":0.0}],
      "bindings":[],"animations":[],
      "particleEmitters":[
        {"id":"particle://sheet-test","enabled":true,"mode":"simulated",
         "maxParticles":1,"spawnRate":10.0,"lifetimeMin":4.0,"lifetimeMax":4.0,
         "position":[32.0,32.0],"positionSpread":[0.0,0.0],
         "velocity":[0.0,0.0],"velocitySpread":[0.0,0.0],"acceleration":[0.0,0.0],
         "sizeStart":24.0,"sizeEnd":24.0,
         "colorStart":[1.0,1.0,1.0,1.0],"colorEnd":[1.0,1.0,1.0,1.0],
         "textureAssetId":"asset://particle/sheet",
         "spriteCols":2,"spriteRows":1,"spriteFps":4.0,
         "blendMode":"additive","seed":7}
      ]
    })json";

    const bool wroteSheetParticleScene = wroteParticleSheet && WriteTextFile(root / L"scene.json", particleSheetSceneJson);
    Step(wroteSheetParticleScene, "写出含 2x1 序列帧加法粒子的场景");

    error.clear();
    const bool sheetParticleLoaded = wroteSheetParticleScene && renderer.Load(root, window, &error);
    if (!sheetParticleLoaded && !error.empty()) std::printf("      Load 失败: %ls\n", error.c_str());
    Step(sheetParticleLoaded, "加载序列帧粒子 D3D11 场景");

    const bool pDraw0 = sheetParticleLoaded && renderer.Draw(0.0f, &error);
    const bool pDraw1 = pDraw0 && renderer.Draw(0.25f, &error);
    pump();
    if (!pDraw1 && !error.empty()) std::printf("      Draw(0.25) 失败: %ls\n", error.c_str());
    Step(pDraw1, "推进至 t=0.25s 生成第 0 帧粒子");

    pixels.clear();
    width = 0;
    height = 0;
    error.clear();
    const bool pRead1 = pDraw1 && renderer.ReadBackPixels(&pixels, &width, &height, &error);
    const bool pFramed1 = pRead1 && width == kSurfaceSize && height == kSurfaceSize &&
        pixels.size() == static_cast<std::size_t>(width) * height * 4u;
    Step(pFramed1, "读回第 0 帧粒子画面");
    if (pFramed1) {
        const auto [cB, cG, cR, cA] = pixelAt(32, 32);
        const auto [bgB, bgG, bgR, bgA] = pixelAt(2, 2);
        std::printf("      particle frame0 center=(%u,%u,%u) corner=(%u,%u,%u)\n", cR, cG, cB, bgR, bgG, bgB);
        Step(cA == 0xFF && cR > 200 && cG < 20 && cB > 100,
             "frame 0 中心为品红(红贴图 additive 叠加暗蓝底色)");
        Step(bgA == 0xFF && bgR < 15 && bgG < 15 && bgB > 100,
             "角点 (2,2) 维持暗蓝背景，未溢出");
    }

    const bool pDraw2 = pDraw1 && renderer.Draw(0.50f, &error);
    pump();
    if (!pDraw2 && !error.empty()) std::printf("      Draw(0.50) 失败: %ls\n", error.c_str());
    Step(pDraw2, "推进至 t=0.50s 切换至序列帧第 1 帧");

    pixels.clear();
    width = 0;
    height = 0;
    error.clear();
    const bool pRead2 = pDraw2 && renderer.ReadBackPixels(&pixels, &width, &height, &error);
    const bool pFramed2 = pRead2 && width == kSurfaceSize && height == kSurfaceSize &&
        pixels.size() == static_cast<std::size_t>(width) * height * 4u;
    Step(pFramed2, "读回第 1 帧粒子画面");
    if (pFramed2) {
        const auto [cB, cG, cR, cA] = pixelAt(32, 32);
        std::printf("      particle frame1 center=(%u,%u,%u)\n", cR, cG, cB);
        Step(cA == 0xFF && cG > 200 && cR < 20 && cB > 100,
             "frame 1 中心切换为青色(绿贴图 additive 叠加暗蓝底色)");
    }

    // Phase 9 (WE-B3/B4): 2.5D depthParallax pixel readback in D3D11.
    //   Albedo: 8x2 split texture (left half x<32 = RED, right half x>=32 = GREEN).
    //   Depth map: 2x4 (top half y<32 = WHITE depth 1.0, bottom half y>=32 = BLACK depth 0.0).
    //   effectStrength=0.25, effectFocus=0.0.
    //   When pointer/x = 1.0 (dir=+1): top half shifts right by 0.25 UV -> (38,16) samples RED,
    //                                   bottom half stays unshifted    -> (38,48) stays GREEN!
    //   When pointer/x = 0.0 (dir=-1): top half shifts left by 0.25 UV  -> (26,16) samples GREEN,
    //                                   bottom half stays unshifted    -> (26,48) stays RED!
    Phase("验证 D3D11 2.5D 深度视差与动态精灵特效(WE-B3/B4)");
    renderer.Reset();
    const bool wroteDepthMap = WriteTopWhiteBottomBlackDepthPng(
        wic.Get(), root / L"assets" / L"depth_map.png");
    Step(wroteDepthMap, "写出 2x4 上白下黑深度图 PNG");

    constexpr std::string_view depthParallaxSceneJson = R"json({
      "schema":1,"id":"scene://selftest-d3d11-depth-parallax","kind":"wallpaper","profile":"wallpaper","rootNodeId":"node://root",
      "nodes":[
        {"id":"node://root","name":"Root","parentId":"","enabled":true,"components":[]},
        {"id":"node://card","name":"DepthCard","parentId":"node://root","enabled":true,"components":[
          {"id":"component://card/transform","kind":"transform","properties":[
            {"name":"position","type":"vec2","default":[0.0,0.0]},
            {"name":"scale","type":"vec2","default":[1.0,1.0]},
            {"name":"rotation","type":"float","default":0.0},
            {"name":"opacity","type":"float","default":1.0}]},
          {"id":"component://card/sprite","kind":"spriteRenderer","properties":[
            {"name":"opacity","type":"float","default":1.0},
            {"name":"tint","type":"color","default":[1.0,1.0,1.0,1.0]},
            {"name":"texture","type":"assetReference","default":"asset://split/albedo"},
            {"name":"maskTexture","type":"assetReference","default":"asset://split/depth"},
            {"name":"effect","type":"string","default":"depthParallax"},
            {"name":"effectStrength","type":"float","default":0.25},
            {"name":"effectFocus","type":"float","default":0.0}]}
        ]}
      ],
      "assets":[
        {"id":"asset://split/albedo","type":"image","source":"assets/particle_sheet.png"},
        {"id":"asset://split/depth","type":"image","source":"assets/depth_map.png"}
      ],
      "shaders":[],"materials":[],
      "inputs":[
        {"id":"input://frame/time","type":"float","default":0.0},
        {"id":"input://pointer/x","type":"float","default":0.5},
        {"id":"input://pointer/y","type":"float","default":0.5}
      ],
      "bindings":[],"animations":[]
    })json";

    const bool wroteParallaxScene = wroteDepthMap && WriteTextFile(root / L"scene.json", depthParallaxSceneJson);
    Step(wroteParallaxScene, "写出含 depthParallax 的 2.5D 视差场景");

    error.clear();
    const bool parallaxLoaded = wroteParallaxScene && renderer.Load(root, window, &error);
    if (!parallaxLoaded && !error.empty()) std::printf("      Load 失败: %ls\n", error.c_str());
    Step(parallaxLoaded, "加载 depthParallax D3D11 场景");

    bool parallaxSetRight = parallaxLoaded && renderer.Runtime() &&
        renderer.Runtime()->SetInput(L"input://pointer/x", 1.0, &error) &&
        renderer.Runtime()->SetInput(L"input://pointer/y", 0.5, &error);
    const bool parallaxDrewRight = parallaxSetRight && renderer.Draw(0.0f, &error);
    pump();
    Step(parallaxDrewRight, "设置 pointer/x=1.0 并绘制深度视差帧");

    pixels.clear();
    width = 0;
    height = 0;
    error.clear();
    const bool parallaxReadRight = parallaxDrewRight && renderer.ReadBackPixels(&pixels, &width, &height, &error);
    const bool parallaxFramedRight = parallaxReadRight && width == kSurfaceSize && height == kSurfaceSize &&
        pixels.size() == static_cast<std::size_t>(width) * height * 4u;
    if (parallaxFramedRight) {
        const auto [tB, tG, tR, tA] = pixelAt(38, 16);
        const auto [bB, bG, bR, bA] = pixelAt(38, 48);
        std::printf("      pointerX=1.0 top(38,16)=(%u,%u,%u) bot(38,48)=(%u,%u,%u)\n", tR, tG, tB, bR, bG, bB);
        Step(tA == 0xFF && tR > 200 && tG < 30,
             "前景白深度区 (38,16) 随指针右移采样到左半红区");
        Step(bA == 0xFF && bG > 200 && bR < 30,
             "背景黑深度区 (38,48) 零位移保持原右半绿区");
    }

    bool parallaxSetLeft = parallaxLoaded && renderer.Runtime() &&
        renderer.Runtime()->SetInput(L"input://pointer/x", 0.0, &error);
    const bool parallaxDrewLeft = parallaxSetLeft && renderer.Draw(0.1f, &error);
    pump();
    pixels.clear();
    width = 0;
    height = 0;
    error.clear();
    const bool parallaxReadLeft = parallaxDrewLeft && renderer.ReadBackPixels(&pixels, &width, &height, &error);
    const bool parallaxFramedLeft = parallaxReadLeft && width == kSurfaceSize && height == kSurfaceSize &&
        pixels.size() == static_cast<std::size_t>(width) * height * 4u;
    if (parallaxFramedLeft) {
        const auto [tB, tG, tR, tA] = pixelAt(26, 16);
        const auto [bB, bG, bR, bA] = pixelAt(26, 48);
        std::printf("      pointerX=0.0 top(26,16)=(%u,%u,%u) bot(26,48)=(%u,%u,%u)\n", tR, tG, tB, bR, bG, bB);
        Step(tA == 0xFF && tG > 200 && tR < 30,
             "前景白深度区 (26,16) 随指针左移采样到右半绿区");
        Step(bA == 0xFF && bR > 200 && bG < 30,
             "背景黑深度区 (26,48) 零位移保持原左半红区");
    }

    // Smoke-verify waterFlow / ripple / foliageSway compile & render cleanly on D3D11.
    for (const char* fxName : {"waterFlow", "ripple", "foliageSway"}) {
        renderer.Reset();
        std::string fxJson(depthParallaxSceneJson);
        const auto pos = fxJson.find("\"depthParallax\"");
        if (pos != std::string::npos) {
            fxJson.replace(pos, std::strlen("\"depthParallax\""), std::string("\"") + fxName + "\"");
        }
        const bool okWrite = WriteTextFile(root / L"scene.json", fxJson);
        error.clear();
        const bool okLoad = okWrite && renderer.Load(root, window, &error);
        const bool okDraw = okLoad && renderer.Draw(0.5f, &error);
        pump();
        if (!okDraw && !error.empty()) std::printf("      effect %s 失败: %ls\n", fxName, error.c_str());
        Step(okDraw, "动态精灵特效在 D3D11 编译并成功渲染");
    }

    // Phase 10 (WE-B5): Extended built-in post-process effects (colorGrading readback +
    // compile/render verification for godRays, chromaticAberration, glitch, depthOfField).
    Phase("验证 D3D11 扩展后处理效果(WE-B5: colorGrading / godRays / chromaticAberration / glitch / depthOfField)");
    renderer.Reset();
    constexpr std::string_view postFxSceneJson = R"json({
      "schema":1,"id":"scene://selftest-d3d11-postfx-web5","kind":"wallpaper","profile":"wallpaper","rootNodeId":"node://root",
      "nodes":[
        {"id":"node://root","name":"Root","parentId":"","enabled":true,"components":[]},
        {"id":"node://bg","name":"BgGray","parentId":"node://root","enabled":true,"components":[
          {"id":"component://bg/transform","kind":"transform","properties":[
            {"name":"position","type":"vec2","default":[0.0,0.0]},
            {"name":"scale","type":"vec2","default":[1.0,1.0]},
            {"name":"rotation","type":"float","default":0.0},
            {"name":"opacity","type":"float","default":1.0}]},
          {"id":"component://bg/sprite","kind":"spriteRenderer","properties":[
            {"name":"opacity","type":"float","default":1.0},
            {"name":"tint","type":"color","default":[0.5,0.5,0.5,1.0]},
            {"name":"materialId","type":"string","default":"material://white"}]}
        ]}
      ],
      "assets":[],"shaders":[],
      "materials":[{"id":"material://white","model":"builtin","builtinName":"solidColor","properties":[
        {"name":"color","type":"color","default":[1.0,1.0,1.0,1.0]}],"textures":[]}],
      "inputs":[{"id":"input://frame/time","type":"float","default":0.0}],
      "bindings":[],"animations":[],
      "postProcesses":[
        {"id":"postfx://grade","effect":"colorGrading","enabled":true,"amount":1.0,"radius":1.0,"softness":0.5}
      ]
    })json";

    const bool wrotePostScene = WriteTextFile(root / L"scene.json", postFxSceneJson);
    error.clear();
    const bool postLoaded = wrotePostScene && renderer.Load(root, window, &error);
    if (!postLoaded && !error.empty()) std::printf("      colorGrading Load 失败: %ls\n", error.c_str());
    const bool postDrew = postLoaded && renderer.Draw(0.5f, &error);
    pump();
    Step(postDrew, "colorGrading 后处理编译并绘制成功");

    pixels.clear();
    width = 0;
    height = 0;
    error.clear();
    const bool postRead = postDrew && renderer.ReadBackPixels(&pixels, &width, &height, &error);
    const bool postFramed = postRead && width == kSurfaceSize && height == kSurfaceSize &&
        pixels.size() == static_cast<std::size_t>(width) * height * 4u;
    if (postFramed) {
        const auto [pB, pG, pR, pA] = pixelAt(32, 32);
        std::printf("      colorGrading gray(128,128,128) -> (%u,%u,%u)\n", pR, pG, pB);
        Step(pA == 0xFF && pR > 145 && pG > 115 && pG < 140 && pB < 110,
             "colorGrading(radius=1.0 暖色温) 令中性灰红升蓝降 (R>G>B)");
    }

    for (const char* fxName : {"godRays", "chromaticAberration", "glitch", "depthOfField"}) {
        renderer.Reset();
        std::string fxJson(postFxSceneJson);
        const auto pos = fxJson.find("\"colorGrading\"");
        if (pos != std::string::npos) {
            fxJson.replace(pos, std::strlen("\"colorGrading\""), std::string("\"") + fxName + "\"");
        }
        const bool okWrite = WriteTextFile(root / L"scene.json", fxJson);
        error.clear();
        const bool okLoad = okWrite && renderer.Load(root, window, &error);
        const bool okDraw = okLoad && renderer.Draw(0.5f, &error);
        pump();
        if (!okDraw && !error.empty()) std::printf("      postfx %s 失败: %ls\n", fxName, error.c_str());
        Step(okDraw, "扩展后处理在 D3D11 编译并成功渲染");
    }

    // Phase 11 (WE-D1): 3D scene (.obj cube + directional light + linear fog) rendered
    // through D3D11 depth-buffered 3D mesh pipeline with pixel readback!
    Phase("验证 D3D11 3D 场景网格、灯光与雾效像素回读(WE-D1)");
    renderer.Reset();
    constexpr std::string_view unitCubeObj =
        "v -0.8 -0.8 -0.8\nv 0.8 -0.8 -0.8\nv 0.8 0.8 -0.8\nv -0.8 0.8 -0.8\n"
        "v -0.8 -0.8  0.8\nv 0.8 -0.8  0.8\nv 0.8 0.8  0.8\nv -0.8 0.8  0.8\n"
        "f 1 4 3 2\nf 5 6 7 8\nf 1 2 6 5\nf 3 4 8 7\nf 1 5 8 4\nf 2 3 7 6\n";
    const bool wroteObjMesh = WriteTextFile(root / L"assets" / L"cube.obj", unitCubeObj);
    Step(wroteObjMesh, "写出 3D 测试立方体 Wavefront .obj 资产");

    constexpr std::string_view scene3DJson = R"json({
      "schema":1,"id":"scene://selftest-d3d11-3d-mesh","kind":"wallpaper","profile":"wallpaper","spatial":"3d","rootNodeId":"node://root",
      "nodes":[
        {"id":"node://root","name":"Root","parentId":"","enabled":true,"components":[
          {"id":"component://root/transform","kind":"transform","properties":[
            {"name":"position","type":"vec2","default":[0.0,0.0]},
            {"name":"scale","type":"vec2","default":[1.0,1.0]},
            {"name":"rotation","type":"float","default":0.0},
            {"name":"opacity","type":"float","default":1.0}]},
          {"id":"component://root/mesh","kind":"custom","properties":[
            {"name":"meshAsset","type":"assetReference","default":"asset://mesh/cube"},
            {"name":"baseColor","type":"color","default":[1.0,0.85,0.2,1.0]}]}
        ]}
      ],
      "assets":[{"id":"asset://mesh/cube","type":"mesh","source":"assets/cube.obj"}],
      "shaders":[],"materials":[],
      "lights":[
        {"id":"light://sun","type":"directional","nodeId":"node://root","color":[1.0,1.0,1.0,1.0],"intensity":1.2,"range":0.0}
      ],
      "fog":[
        {"id":"fog://mist","mode":"linear","color":[0.05,0.12,0.45,1.0],"start":6.0,"end":24.0}
      ],
      "inputs":[{"id":"input://frame/time","type":"float","default":0.0}],
      "bindings":[],"animations":[]
    })json";

    const bool wrote3DScene = wroteObjMesh && WriteTextFile(root / L"scene.json", scene3DJson);
    error.clear();
    const bool loaded3D = wrote3DScene && renderer.Load(root, window, &error);
    if (!loaded3D && !error.empty()) std::printf("      3D Load 失败: %ls\n", error.c_str());
    Step(loaded3D, "D3D11 成功加载 spatial:3d 网格/灯光/雾场景");

    const bool drew3D = loaded3D && renderer.Draw(0.4f, &error);
    pump();
    if (!drew3D && !error.empty()) std::printf("      3D Draw 失败: %ls\n", error.c_str());
    Step(drew3D, "D3D11 成功渲染 3D 立方体一帧");

    pixels.clear();
    width = 0;
    height = 0;
    error.clear();
    const bool read3D = drew3D && renderer.ReadBackPixels(&pixels, &width, &height, &error);
    const bool framed3D = read3D && width == kSurfaceSize && height == kSurfaceSize &&
        pixels.size() == static_cast<std::size_t>(width) * height * 4u;
    Step(framed3D, "把 64x64 3D 场景像素读回 CPU");
    if (framed3D) {
        const auto [bgB, bgG, bgR, bgA] = pixelAt(2, 2);
        const auto [cB, cG, cR, cA] = pixelAt(32, 32);
        std::printf("      3D corner(fog)=(%u,%u,%u) center(lit cube)=(%u,%u,%u)\n", bgR, bgG, bgB, cR, cG, cB);
        Step(bgA == 0xFF && bgB > 90 && bgR < 30,
             "角点 (2,2) 呈现蓝色雾背景");
        Step(cA == 0xFF && cR > 90 && cG > 70 && cR > bgR + 50,
             "中心 (32,32) 呈现受方向光照亮的暖黄色 3D 立方体像素");
    }

    // Phase 12 (WE-D2): 2D Puppet mesh deformation in D3D11 (sway mode moves bottom
    // vertices visibly across time t=0.0 -> t=0.4s on the split red/green texture).
    Phase("验证 D3D11 2D Puppet 控制点网格实时形变(WE-D2)");
    renderer.Reset();
    constexpr std::string_view puppetSceneJson = R"json({
      "schema":1,"id":"scene://selftest-d3d11-puppet","kind":"wallpaper","profile":"wallpaper","rootNodeId":"node://root",
      "nodes":[
        {"id":"node://root","name":"Root","parentId":"","enabled":true,"components":[]},
        {"id":"node://puppet","name":"PuppetLayer","parentId":"node://root","enabled":true,"components":[
          {"id":"component://puppet/transform","kind":"transform","properties":[
            {"name":"position","type":"vec2","default":[0.0,0.0]},
            {"name":"scale","type":"vec2","default":[1.0,1.0]},
            {"name":"rotation","type":"float","default":0.0},
            {"name":"opacity","type":"float","default":1.0}]},
          {"id":"component://puppet/sprite","kind":"spriteRenderer","properties":[
            {"name":"opacity","type":"float","default":1.0},
            {"name":"tint","type":"color","default":[1.0,1.0,1.0,1.0]},
            {"name":"texture","type":"assetReference","default":"asset://split/albedo"},
            {"name":"puppetMode","type":"string","default":"sway"},
            {"name":"puppetCols","type":"int","default":8},
            {"name":"puppetRows","type":"int","default":8},
            {"name":"puppetAmplitude","type":"float","default":0.16},
            {"name":"puppetSpeed","type":"float","default":2.5}]}
        ]}
      ],
      "assets":[{"id":"asset://split/albedo","type":"image","source":"assets/particle_sheet.png"}],
      "shaders":[],"materials":[],
      "inputs":[{"id":"input://frame/time","type":"float","default":0.0}],
      "bindings":[],"animations":[]
    })json";

    const bool wrotePuppetScene = WriteTextFile(root / L"scene.json", puppetSceneJson);
    error.clear();
    const bool puppetLoaded = wrotePuppetScene && renderer.Load(root, window, &error);
    if (!puppetLoaded && !error.empty()) std::printf("      Puppet Load 失败: %ls\n", error.c_str());
    Step(puppetLoaded, "D3D11 成功加载 2D Puppet 网格形变场景");

    std::vector<unsigned char> puppetFrame0, puppetFrame1;
    const bool pupDraw0 = puppetLoaded && renderer.Draw(0.0f, &error) &&
        renderer.ReadBackPixels(&puppetFrame0, &width, &height, &error);
    const bool pupDraw1 = pupDraw0 && renderer.Draw(0.4f, &error) &&
        renderer.ReadBackPixels(&puppetFrame1, &width, &height, &error);
    pump();
    Step(pupDraw1 && puppetFrame0.size() == puppetFrame1.size() && !puppetFrame0.empty(),
         "D3D11 成功渲染并回读 Puppet t=0.0 与 t=0.4 两帧");
    if (pupDraw1 && puppetFrame0.size() == puppetFrame1.size()) {
        unsigned diffPixels = 0;
        for (std::size_t i = 0; i + 3 < puppetFrame0.size(); i += 4) {
            const int d = std::abs(static_cast<int>(puppetFrame0[i]) - static_cast<int>(puppetFrame1[i])) +
                          std::abs(static_cast<int>(puppetFrame0[i + 1]) - static_cast<int>(puppetFrame1[i + 1])) +
                          std::abs(static_cast<int>(puppetFrame0[i + 2]) - static_cast<int>(puppetFrame1[i + 2]));
            if (d > 40) ++diffPixels;
        }
        std::printf("      puppet sway diffPixels(t=0 -> t=0.4)=%u\n", diffPixels);
        Step(diffPixels > 20, "Puppet 动态顶点网格随时间产生可观测像素形变");
    }

    // Phase 13: Native D3D11 GPU skeletal skinning for animated glTF 2.0 (.glb).
    // A 2-bone rigged green quad sits on the left at t=0.0 and Bone 1 translates it +1.7 X
    // to the right at t=1.0 on the GPU vertex shader (cbuffer WhaleMeshSkin3D : register(b2)).
    Phase("验证 D3D11 原生 GPU 骨骼蒙皮动画(glTF/GLB/VRM)");
    renderer.Reset();
    std::vector<std::uint8_t> rigBin;
    auto appendRig = [&](const void* ptr, std::size_t n) -> std::size_t {
        while (rigBin.size() % 4u != 0u) rigBin.push_back(0u);
        const std::size_t off = rigBin.size();
        rigBin.resize(off + n);
        std::memcpy(rigBin.data() + off, ptr, n);
        return off;
    };
    const float quadPos[12] = {
        -1.4f, -0.6f, 0.0f,
        -0.3f, -0.6f, 0.0f,
        -0.3f,  0.6f, 0.0f,
        -1.4f,  0.6f, 0.0f,
    };
    const float quadNrm[12] = {
        0.0f, 0.0f, -1.0f,
        0.0f, 0.0f, -1.0f,
        0.0f, 0.0f, -1.0f,
        0.0f, 0.0f, -1.0f,
    };
    const std::uint8_t quadJnt[16] = {
        1, 0, 0, 0,
        1, 0, 0, 0,
        1, 0, 0, 0,
        1, 0, 0, 0,
    };
    const float quadWgt[16] = {
        1.0f, 0.0f, 0.0f, 0.0f,
        1.0f, 0.0f, 0.0f, 0.0f,
        1.0f, 0.0f, 0.0f, 0.0f,
        1.0f, 0.0f, 0.0f, 0.0f,
    };
    const std::uint16_t quadIdx[6] = {0u, 1u, 2u, 0u, 2u, 3u};
    const float rigIbm[32] = {
        1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1,
        1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1,
    };
    const float rigTimes[2] = {0.0f, 1.0f};
    const float rigTrans[6] = {0.0f, 0.0f, 0.0f, 1.7f, 0.0f, 0.0f};

    const std::size_t offPos = appendRig(quadPos, sizeof(quadPos));
    const std::size_t offNrm = appendRig(quadNrm, sizeof(quadNrm));
    const std::size_t offJnt = appendRig(quadJnt, sizeof(quadJnt));
    const std::size_t offWgt = appendRig(quadWgt, sizeof(quadWgt));
    const std::size_t offIdx = appendRig(quadIdx, sizeof(quadIdx));
    const std::size_t offIbm = appendRig(rigIbm, sizeof(rigIbm));
    const std::size_t offTim = appendRig(rigTimes, sizeof(rigTimes));
    const std::size_t offTrn = appendRig(rigTrans, sizeof(rigTrans));
    while (rigBin.size() % 4u != 0u) rigBin.push_back(0u);

    std::string rigJson =
        std::string("{\"asset\":{\"version\":\"2.0\"},\"bufferViews\":[") +
        "{\"buffer\":0,\"byteOffset\":" + std::to_string(offPos) + ",\"byteLength\":" + std::to_string(sizeof(quadPos)) + "}," +
        "{\"buffer\":0,\"byteOffset\":" + std::to_string(offNrm) + ",\"byteLength\":" + std::to_string(sizeof(quadNrm)) + "}," +
        "{\"buffer\":0,\"byteOffset\":" + std::to_string(offJnt) + ",\"byteLength\":" + std::to_string(sizeof(quadJnt)) + "}," +
        "{\"buffer\":0,\"byteOffset\":" + std::to_string(offWgt) + ",\"byteLength\":" + std::to_string(sizeof(quadWgt)) + "}," +
        "{\"buffer\":0,\"byteOffset\":" + std::to_string(offIdx) + ",\"byteLength\":" + std::to_string(sizeof(quadIdx)) + "}," +
        "{\"buffer\":0,\"byteOffset\":" + std::to_string(offIbm) + ",\"byteLength\":" + std::to_string(sizeof(rigIbm)) + "}," +
        "{\"buffer\":0,\"byteOffset\":" + std::to_string(offTim) + ",\"byteLength\":" + std::to_string(sizeof(rigTimes)) + "}," +
        "{\"buffer\":0,\"byteOffset\":" + std::to_string(offTrn) + ",\"byteLength\":" + std::to_string(sizeof(rigTrans)) + "}]," +
        "\"accessors\":[" +
        "{\"bufferView\":0,\"componentType\":5126,\"count\":4,\"type\":\"VEC3\"}," +
        "{\"bufferView\":1,\"componentType\":5126,\"count\":4,\"type\":\"VEC3\"}," +
        "{\"bufferView\":2,\"componentType\":5121,\"count\":4,\"type\":\"VEC4\"}," +
        "{\"bufferView\":3,\"componentType\":5126,\"count\":4,\"type\":\"VEC4\"}," +
        "{\"bufferView\":4,\"componentType\":5123,\"count\":6,\"type\":\"SCALAR\"}," +
        "{\"bufferView\":5,\"componentType\":5126,\"count\":2,\"type\":\"MAT4\"}," +
        "{\"bufferView\":6,\"componentType\":5126,\"count\":2,\"type\":\"SCALAR\"}," +
        "{\"bufferView\":7,\"componentType\":5126,\"count\":2,\"type\":\"VEC3\"}]," +
        "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0,\"NORMAL\":1,\"JOINTS_0\":2,\"WEIGHTS_0\":3},\"indices\":4}]}]," +
        "\"nodes\":[{\"name\":\"Mesh\",\"mesh\":0,\"skin\":0},{\"name\":\"Bone0\",\"children\":[2]},{\"name\":\"Bone1\"}]," +
        "\"skins\":[{\"joints\":[1,2],\"inverseBindMatrices\":5}]," +
        "\"animations\":[{\"name\":\"Slide\",\"samplers\":[{\"input\":6,\"output\":7,\"interpolation\":\"LINEAR\"}]," +
        "\"channels\":[{\"sampler\":0,\"target\":{\"node\":2,\"path\":\"translation\"}}]}]}";
    while (rigJson.size() % 4u != 0u) rigJson.push_back(' ');

    const std::uint32_t rigTotal = static_cast<std::uint32_t>(12u + 8u + rigJson.size() + 8u + rigBin.size());
    std::vector<std::uint8_t> rigGlb(rigTotal, 0u);
    auto writeRigU32 = [&](std::size_t off, std::uint32_t val) { std::memcpy(rigGlb.data() + off, &val, 4u); };
    writeRigU32(0, 0x46546C67u);
    writeRigU32(4, 2u);
    writeRigU32(8, rigTotal);
    writeRigU32(12, static_cast<std::uint32_t>(rigJson.size()));
    writeRigU32(16, 0x4E4F534Au);
    std::memcpy(rigGlb.data() + 20, rigJson.data(), rigJson.size());
    const std::size_t rigBinOff = 20u + rigJson.size();
    writeRigU32(rigBinOff, static_cast<std::uint32_t>(rigBin.size()));
    writeRigU32(rigBinOff + 4, 0x004E4942u);
    std::memcpy(rigGlb.data() + rigBinOff + 8, rigBin.data(), rigBin.size());

    const bool wroteRigGlb = WriteTextFile(
        root / L"assets" / L"rigged.glb",
        std::string_view(reinterpret_cast<const char*>(rigGlb.data()), rigGlb.size()));
    Step(wroteRigGlb, "写出带骨骼动画测试 rigged.glb 资产");

    constexpr std::string_view riggedSceneJson = R"json({
      "schema":1,"id":"scene://selftest-d3d11-gpu-skinning","kind":"wallpaper","profile":"wallpaper","spatial":"3d","rootNodeId":"node://root",
      "nodes":[
        {"id":"node://root","name":"Root","parentId":"","enabled":true,"components":[
          {"id":"component://root/transform","kind":"transform","properties":[
            {"name":"position","type":"vec2","default":[0.0,0.0]},
            {"name":"scale","type":"vec2","default":[1.0,1.0]},
            {"name":"rotation","type":"float","default":0.0},
            {"name":"opacity","type":"float","default":1.0},
            {"name":"cameraPosition","type":"vec3","default":[0.0,0.0,-3.5]},
            {"name":"cameraTarget","type":"vec3","default":[0.0,0.0,0.0]},
            {"name":"position3D","type":"vec3","default":[0.0,0.0,0.0]},
            {"name":"rotation3D","type":"vec3","default":[0.0,0.0,0.0]},
            {"name":"scale3D","type":"vec3","default":[1.0,1.0,1.0]},
            {"name":"direction3D","type":"vec3","default":[0.0,0.0,1.0]}]},
          {"id":"component://root/mesh","kind":"custom","properties":[
            {"name":"meshAsset","type":"assetReference","default":"asset://mesh/rigged"},
            {"name":"baseColor","type":"color","default":[0.2,0.95,0.45,1.0]},
            {"name":"animationClip","type":"string","default":"Slide"},
            {"name":"animationSpeed","type":"float","default":1.0},
            {"name":"animationLoop","type":"bool","default":false}]}
        ]}
      ],
      "assets":[{"id":"asset://mesh/rigged","type":"mesh","source":"assets/rigged.glb"}],
      "shaders":[],"materials":[],
      "lights":[
        {"id":"light://front","type":"directional","nodeId":"node://root","color":[1.0,1.0,1.0,1.0],"intensity":1.1,"range":0.0}
      ],
      "fog":[
        {"id":"fog://mist","mode":"linear","color":[0.05,0.12,0.45,1.0],"start":6.0,"end":24.0}
      ],
      "inputs":[{"id":"input://frame/time","type":"float","default":0.0}],
      "bindings":[],"animations":[]
    })json";

    const bool wroteRigScene = wroteRigGlb && WriteTextFile(root / L"scene.json", riggedSceneJson);
    error.clear();
    const bool loadedRig = wroteRigScene && renderer.Load(root, window, &error);
    if (!loadedRig && !error.empty()) std::printf("      GPU skinning Load 失败: %ls\n", error.c_str());
    Step(loadedRig, "D3D11 成功加载 GPU 骨骼蒙皮 GLB 场景");

    std::vector<unsigned char> rigFrame0, rigFrame1;
    const bool rigDraw0 = loadedRig && renderer.Draw(0.0f, &error) &&
        renderer.ReadBackPixels(&rigFrame0, &width, &height, &error);
    const bool rigDraw1 = rigDraw0 && renderer.Draw(1.0f, &error) &&
        renderer.ReadBackPixels(&rigFrame1, &width, &height, &error);
    pump();
    Step(rigDraw1 && rigFrame0.size() == rigFrame1.size() && !rigFrame0.empty(),
         "D3D11 成功渲染并回读骨骼蒙皮 t=0.0 与 t=1.0 两帧");
    if (rigDraw1 && width == kSurfaceSize && height == kSurfaceSize) {
        auto pxFrom = [&](const std::vector<unsigned char>& buf, unsigned x, unsigned y) {
            const std::size_t off = (static_cast<std::size_t>(y) * width + x) * 4u;
            return std::tuple<unsigned, unsigned, unsigned, unsigned>(buf[off], buf[off + 1], buf[off + 2], buf[off + 3]);
        };
        const auto [l0B, l0G, l0R, l0A] = pxFrom(rigFrame0, 16, 32);
        const auto [r0B, r0G, r0R, r0A] = pxFrom(rigFrame0, 48, 32);
        const auto [l1B, l1G, l1R, l1A] = pxFrom(rigFrame1, 16, 32);
        const auto [r1B, r1G, r1R, r1A] = pxFrom(rigFrame1, 48, 32);
        std::printf("      skin t=0 left=(%u,%u,%u) right=(%u,%u,%u); t=1 left=(%u,%u,%u) right=(%u,%u,%u)\n",
                    l0R, l0G, l0B, r0R, r0G, r0B, l1R, l1G, l1B, r1R, r1G, r1B);
        Step(l0A == 0xFF && l0G > 160 && l0G > l0R + 60 && r0B > 90 && r0R < 30,
             "t=0.0 左侧像素为绿色蒙皮网格、右侧为蓝色雾背景");
        Step(l1A == 0xFF && l1B > 90 && l1R < 30 && r1G > 160 && r1G > r1R + 60,
             "t=1.0 GPU 骨骼蒙皮将网格移至右侧：左侧变蓝雾、右侧变绿色");
    }

    Phase("销毁渲染器(离开作用域)");
    Phase("释放 COM 对象(必须在 CoUninitialize 之前)");
    if (window) DestroyWindow(window);
    UnregisterClassW(kTestWindowClass, wc.hInstance);
    // Every COM object goes away *before* the apartment does. Not tidiness — releasing
    // COM objects on an uninitialized apartment is undefined behaviour, and it is what
    // killed the first run: `renderer` held a device, a swap chain and render targets, and
    // `wic` held the imaging factory, and both were destroyed at scope exit, i.e. after
    // CoUninitialize had already torn the apartment down. 0xC0000005 with nothing before
    // it in the log.
    //
    // WhaleSceneD2DRenderer's self-test spells the same discipline out as five explicit
    // Reset() calls before its CoUninitialize; this is that list, one file over.
    renderer.Reset();
    wic.Reset();
    fs::remove_all(root, ec);
    if (shouldUninitialize) CoUninitialize();

    std::printf("\n%s(%d 处失败)\n", failures == 0 ? "ALL CHECKS PASSED" : "FAILED", failures);
    return failures == 0 ? 0 : 1;
}
