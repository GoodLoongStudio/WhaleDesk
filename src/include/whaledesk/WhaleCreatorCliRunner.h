#pragma once

// Layer 5 (AI Creator Skill): Optional native Windows execution runner for
// `WhaleDesK.exe --validate-package` and `--render-preview`.
// Reuses WhaleDesK's real package loader, serializer, D2D/D3D11 renderers, and
// WIC PNG encoder so external multimodal Agents on Windows get exact diagnostics
// and rendered PNG frames to inspect visually.

#include "whaledesk/WhaleContentArchive.h"
#include "whaledesk/WhaleContentPackage.h"
#include "whaledesk/WhaleCreatorCliPolicy.h"
#include "whaledesk/WhaleParticleSerializer.h"
#include "whaledesk/WhaleSceneBackendGap.h"
#include "whaledesk/WhaleSceneD2DRenderer.h"
#include "whaledesk/WhaleSceneD3D11Renderer.h"
#include "whaledesk/WhaleSceneSerializer.h"

#include <windows.h>
#include <d2d1.h>
#include <d2d1helper.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace whaledesk::creator {

namespace creator_cli_detail {

namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

constexpr wchar_t kPreviewWindowClass[] = L"WhaleDesK.Native.CreatorPreviewSurface";

inline std::string WideToUtf8Cli(std::wstring_view value) {
    if (value.empty()) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
                                           nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<std::size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
                        out.data(), needed, nullptr, nullptr);
    return out;
}

inline void EmitCliOutput(std::string_view text, const std::wstring& optionalFilePath) {
    if (!optionalFilePath.empty()) {
        std::error_code ec;
        const fs::path p(optionalFilePath);
        if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
        std::ofstream out(p, std::ios::binary | std::ios::trunc);
        if (out) {
            out.write(text.data(), static_cast<std::streamsize>(text.size()));
            out.put('\n');
        }
    }
    if (AttachConsole(ATTACH_PARENT_PROCESS) || GetStdHandle(STD_OUTPUT_HANDLE) != nullptr) {
        std::fwrite(text.data(), 1, text.size(), stdout);
        std::fputc('\n', stdout);
        std::fflush(stdout);
    }
}

inline bool WriteBgraPng(
    IWICImagingFactory* wic,
    const fs::path& outputPath,
    const unsigned char* bgra,
    unsigned width,
    unsigned height) {
    if (!wic || !bgra || width == 0 || height == 0) return false;
    ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(stream.GetAddressOf()))) return false;
    if (FAILED(stream->InitializeFromFilename(outputPath.c_str(), GENERIC_WRITE))) return false;
    ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.GetAddressOf()))) return false;
    if (FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))) return false;
    ComPtr<IWICBitmapFrameEncode> frame;
    if (FAILED(encoder->CreateNewFrame(frame.GetAddressOf(), nullptr))) return false;
    if (FAILED(frame->Initialize(nullptr))) return false;
    if (FAILED(frame->SetSize(width, height))) return false;
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(frame->SetPixelFormat(&fmt))) return false;
    const UINT stride = width * 4u;
    const UINT total = stride * height;
    if (FAILED(frame->WritePixels(height, stride, total, const_cast<BYTE*>(bgra)))) return false;
    if (FAILED(frame->Commit())) return false;
    return SUCCEEDED(encoder->Commit());
}

inline bool InspectScenePackage(
    const fs::path& packageRoot,
    content::LoadedWhaleContentPackage* package,
    content::SceneRuntimeDefinition* definition,
    std::string* routeOut,
    std::wstring* d2dGapOut,
    std::wstring* errorOut) {
    std::wstring err;
    if (!content::WhaleContentPackage::Load(packageRoot, package, &err)) {
        if (errorOut) *errorOut = err;
        return false;
    }
    if (!content::WhaleSceneSerializer::DeserializePackage(*package, definition, &err)) {
        if (errorOut) *errorOut = err;
        return false;
    }
    if (!content::WhaleParticleSerializer::DeserializeEmitters(package->entrySourceUtf8, definition, &err)) {
        if (errorOut) *errorOut = err;
        return false;
    }
    const auto d2dGaps = content::JudgeSceneAgainstBackend(*definition, content::ContentBackend::D2D);
    bool needsD3D11 = !d2dGaps.Empty();
    for (const auto& mat : definition->materials) {
        if (mat.model == content::MaterialModel::Programmable) needsD3D11 = true;
    }
    if (routeOut) *routeOut = needsD3D11 ? "d3d11" : "d2d";
    if (d2dGapOut) *d2dGapOut = d2dGaps.Summary();
    return true;
}

} // namespace creator_cli_detail

inline int RunCreatorCliCommand(HINSTANCE instance, const CreatorCliOptions& opt) {
    using namespace creator_cli_detail;
    if (opt.action == CreatorCliAction::None) return -1;

    if (opt.action == CreatorCliAction::PackPackage) {
        std::wstring packErr;
        content::LoadedWhaleContentPackage srcPkg;
        if (!content::WhaleContentPackage::Load(fs::path(opt.packagePath), &srcPkg, &packErr)) {
            EmitCliOutput(FormatValidatePackageJson(false, "unknown", WideToUtf8Cli(packErr)), L"");
            return 1;
        }
        fs::path outArchive = opt.outputPath.empty() ? fs::path{} : fs::path(opt.outputPath);
        if (outArchive.empty()) {
            fs::path src(opt.packagePath);
            if (!src.has_filename() && src.has_parent_path()) src = src.parent_path();
            const wchar_t* ext = srcPkg.manifest.kind == content::ContentKind::Widget ? L".wdwidget" : L".wdwall";
            outArchive = src;
            outArchive.replace_extension(ext);
            if (outArchive == src) outArchive += ext;
        }
        if (!content::WhaleContentArchive::PackDirectory(fs::path(opt.packagePath), outArchive, &packErr)) {
            EmitCliOutput(FormatValidatePackageJson(false, "unknown", WideToUtf8Cli(packErr)), L"");
            return 1;
        }
        const std::string okJson = "{\"ok\":true,\"archive\":\"" +
            EscapeCreatorCliJson(WideToUtf8Cli(outArchive.wstring())) + "\"}";
        EmitCliOutput(okJson, L"");
        return 0;
    }

    content::LoadedWhaleContentPackage package;
    content::SceneRuntimeDefinition definition;
    std::string route = "unknown";
    std::wstring gapSummary;
    std::wstring error;

    const bool isArchive = content::WhaleContentArchive::IsZipArchiveFile(fs::path(opt.packagePath));
    const bool valid = InspectScenePackage(
        fs::path(opt.packagePath), &package, &definition, &route, &gapSummary, &error);

    if (opt.action == CreatorCliAction::ValidatePackage) {
        const std::string json = FormatValidatePackageJson(
            valid, route, WideToUtf8Cli(error), WideToUtf8Cli(gapSummary));
        EmitCliOutput(json, opt.outputPath);
        return valid ? 0 : 1;
    }

    if (!valid) {
        const std::string json = FormatValidatePackageJson(
            false, route, WideToUtf8Cli(error), WideToUtf8Cli(gapSummary));
        EmitCliOutput(json, opt.outputPath.empty() ? L"" : (fs::path(opt.outputPath) / L"preview.json").wstring());
        return 1;
    }

    struct TempDirGuard {
        fs::path path;
        ~TempDirGuard() {
            if (!path.empty()) {
                std::error_code ec;
                fs::remove_all(path, ec);
            }
        }
    } tempExtract;

    fs::path renderPackagePath(opt.packagePath);
    if (isArchive) {
        std::error_code ec;
        const wchar_t* ext = package.manifest.kind == content::ContentKind::Widget ? L".wdwidget" : L".wdwall";
        tempExtract.path = fs::temp_directory_path(ec) /
            (L"WhaleDesK-Preview-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
             std::to_wstring(GetTickCount64()) + ext);
        if (!content::WhaleContentArchive::ExtractToDirectory(fs::path(opt.packagePath), tempExtract.path, &error)) {
            EmitCliOutput(FormatValidatePackageJson(false, route, WideToUtf8Cli(error), WideToUtf8Cli(gapSummary)),
                          opt.outputPath.empty() ? L"" : (fs::path(opt.outputPath) / L"preview.json").wstring());
            return 1;
        }
        renderPackagePath = tempExtract.path;
    }

    const fs::path outDir = opt.outputPath.empty()
        ? (isArchive ? (fs::path(opt.packagePath).parent_path() / L"_preview")
                     : (fs::path(opt.packagePath) / L"_preview"))
        : fs::path(opt.outputPath);
    std::error_code ec;
    fs::create_directories(outDir, ec);

    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(wic.GetAddressOf())))) {
        EmitCliOutput(FormatValidatePackageJson(false, route, "Cannot create WIC imaging factory."),
                      (outDir / L"preview.json").wstring());
        return 2;
    }

    std::vector<std::string> writtenFiles;
    const bool useD3D11 = (package.manifest.kind == content::ContentKind::Wallpaper) && (route == "d3d11");

    if (useD3D11) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.hInstance = instance;
        wc.lpfnWndProc = DefWindowProcW;
        wc.lpszClassName = kPreviewWindowClass;
        RegisterClassExW(&wc);

        RECT wr{0, 0, static_cast<LONG>(opt.width), static_cast<LONG>(opt.height)};
        AdjustWindowRectEx(&wr, WS_POPUP, FALSE, WS_EX_TOOLWINDOW);
        HWND hwnd = CreateWindowExW(
            WS_EX_TOOLWINDOW, kPreviewWindowClass, L"WhaleDesK Preview",
            WS_POPUP, -32000, -32000, wr.right - wr.left, wr.bottom - wr.top,
            nullptr, nullptr, instance, nullptr);
        if (!hwnd) {
            EmitCliOutput(FormatValidatePackageJson(false, route, "Cannot create offscreen preview window."),
                          (outDir / L"preview.json").wstring());
            return 2;
        }

        content::WhaleSceneD3D11Renderer renderer;
        bool ok = renderer.Load(renderPackagePath, hwnd, &error);
        for (std::size_t i = 0; ok && i < opt.times.size(); ++i) {
            std::vector<unsigned char> bgra;
            unsigned rw = 0, rh = 0;
            if (!renderer.Draw(opt.times[i], &error) ||
                !renderer.ReadBackPixels(&bgra, &rw, &rh, &error)) {
                ok = false;
                break;
            }
            const fs::path pngPath = outDir / (L"frame_" + std::to_wstring(i) + L".png");
            if (!WriteBgraPng(wic.Get(), pngPath, bgra.data(), rw, rh)) {
                error = L"Failed to write rendered PNG: " + pngPath.wstring();
                ok = false;
                break;
            }
            writtenFiles.push_back(WideToUtf8Cli(pngPath.wstring()));
        }
        renderer.Reset();
        DestroyWindow(hwnd);
        UnregisterClassW(kPreviewWindowClass, instance);

        if (!ok) {
            EmitCliOutput(FormatValidatePackageJson(false, route, WideToUtf8Cli(error)),
                          (outDir / L"preview.json").wstring());
            return 1;
        }
    } else {
        ComPtr<ID2D1Factory> d2d;
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf()))) {
            EmitCliOutput(FormatValidatePackageJson(false, route, "Cannot create Direct2D factory."),
                          (outDir / L"preview.json").wstring());
            return 2;
        }
        ComPtr<IWICBitmap> wicBitmap;
        if (FAILED(wic->CreateBitmap(opt.width, opt.height, GUID_WICPixelFormat32bppPBGRA,
                                     WICBitmapCacheOnDemand, wicBitmap.GetAddressOf()))) {
            EmitCliOutput(FormatValidatePackageJson(false, route, "Cannot create WIC bitmap target."),
                          (outDir / L"preview.json").wstring());
            return 2;
        }
        const auto props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f, 96.0f);
        ComPtr<ID2D1RenderTarget> rt;
        if (FAILED(d2d->CreateWicBitmapRenderTarget(wicBitmap.Get(), props, rt.GetAddressOf()))) {
            EmitCliOutput(FormatValidatePackageJson(false, route, "Cannot create D2D WIC render target."),
                          (outDir / L"preview.json").wstring());
            return 2;
        }

        content::WhaleSceneD2DRenderer renderer;
        bool ok = renderer.Load(renderPackagePath, rt.Get(), &error);
        const D2D1_SIZE_F canvasSize = D2D1::SizeF(static_cast<float>(opt.width), static_cast<float>(opt.height));
        for (std::size_t i = 0; ok && i < opt.times.size(); ++i) {
            rt->BeginDraw();
            rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 1.0f));
            const bool drew = renderer.Draw(opt.times[i], canvasSize, &error);
            const HRESULT endHr = rt->EndDraw();
            if (!drew || FAILED(endHr)) {
                if (error.empty()) error = L"Direct2D preview draw failed.";
                ok = false;
                break;
            }
            ComPtr<IWICBitmapLock> lock;
            WICRect lockRect{0, 0, static_cast<INT>(opt.width), static_cast<INT>(opt.height)};
            UINT bufSize = 0, stride = 0;
            BYTE* ptr = nullptr;
            if (FAILED(wicBitmap->Lock(&lockRect, WICBitmapLockRead, lock.GetAddressOf())) ||
                FAILED(lock->GetStride(&stride)) ||
                FAILED(lock->GetDataPointer(&bufSize, &ptr)) || !ptr) {
                error = L"Cannot lock WIC preview bitmap.";
                ok = false;
                break;
            }
            std::vector<unsigned char> tight(static_cast<std::size_t>(opt.width) * opt.height * 4u);
            for (unsigned y = 0; y < opt.height; ++y) {
                std::memcpy(tight.data() + static_cast<std::size_t>(y) * opt.width * 4u,
                            ptr + static_cast<std::size_t>(y) * stride,
                            static_cast<std::size_t>(opt.width) * 4u);
            }
            lock.Reset();
            const fs::path pngPath = outDir / (L"frame_" + std::to_wstring(i) + L".png");
            if (!WriteBgraPng(wic.Get(), pngPath, tight.data(), opt.width, opt.height)) {
                error = L"Failed to write rendered PNG: " + pngPath.wstring();
                ok = false;
                break;
            }
            writtenFiles.push_back(WideToUtf8Cli(pngPath.wstring()));
        }
        renderer.Reset();
        if (!ok) {
            EmitCliOutput(FormatValidatePackageJson(false, route, WideToUtf8Cli(error)),
                          (outDir / L"preview.json").wstring());
            return 1;
        }
    }

    std::ostringstream ss;
    ss << "{\"ok\":true,\"backendRoute\":\"" << EscapeCreatorCliJson(route)
       << "\",\"width\":" << opt.width << ",\"height\":" << opt.height << ",\"frames\":[";
    for (std::size_t i = 0; i < writtenFiles.size(); ++i) {
        if (i != 0) ss << ',';
        ss << "\"" << EscapeCreatorCliJson(writtenFiles[i]) << "\"";
    }
    ss << "]}";
    EmitCliOutput(ss.str(), (outDir / L"preview.json").wstring());
    return 0;
}

} // namespace whaledesk::creator
