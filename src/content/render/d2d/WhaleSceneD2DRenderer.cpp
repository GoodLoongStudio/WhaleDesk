#include "whaledesk/WhaleSceneD2DRenderer.h"

#include "whaledesk/WhaleAnchorPolicy.h"
#include "whaledesk/WhaleClipGeometry.h"
#include "whaledesk/WhaleInputBus.h"
#include "whaledesk/WhaleLayerParallax.h"
#include "whaledesk/WhaleAssetDatabase.h"
#include "whaledesk/WhaleAnalyticParticleField.h"
#include "whaledesk/WhaleContentDataBinding.h"
#include "whaledesk/WhaleContentDefinitionLoader.h"
#include "whaledesk/WhaleContentPackage.h"
#include "whaledesk/WhaleD2DTextureLoader.h"
#include "whaledesk/WhaleDWritePackageFonts.h"
#include "whaledesk/WhaleFontAssetPolicy.h"
#include "whaledesk/WhaleSceneRuntime.h"
#include "whaledesk/WhaleSceneSerializer.h"
#include "whaledesk/WhaleSceneSpriteOrder.h"
#include "whaledesk/WhaleSpriteBlendMode.h"
#include "whaledesk/WhaleSpriteEffectPolicy.h"
#include "whaledesk/WhaleVideoAssetPolicy.h"
#include "whaledesk/WhaleSpriteMaskPolicy.h"
#include "whaledesk/WhaleSpriteMaterialPolicy.h"

#include <windows.h>
#include <d2d1helper.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <limits>
#include <optional>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;

namespace whaledesk::content {
namespace {

constexpr std::wstring_view kFrameTimeInput = L"input://frame/time";

bool Fail(std::wstring* error, std::wstring message) {
    if (error) *error = std::move(message);
    return false;
}

const PropertyDefinition* FindDefinitionProperty(const SceneComponentDefinition& component, std::wstring_view name) {
    for (const auto& property : component.properties) if (property.name == name) return &property;
    return nullptr;
}

const PropertyDefinition* FindMaterialProperty(const MaterialDefinition& material, std::wstring_view name) {
    for (const auto& property : material.properties) if (property.name == name) return &property;
    return nullptr;
}

const SceneComponentDefinition* FindTransform(const SceneNodeDefinition& node) noexcept {
    for (const auto& component : node.components) {
        if (component.kind == ComponentKind::Transform) return &component;
    }
    return nullptr;
}

// The materialId as authored, without any fallback. The material policy needs the
// distinction: "author wrote no materialId" and "author wrote a materialId that names
// nothing" are different situations, and only the second is a mistake worth reporting.
//
// Live value first, declared default second — the order the D3D11 backend's MaterialIdFor
// uses. Reading only the default here would have left a runtime-driven materialId (an
// animation, a parameter binding) invisible to this backend while the other one honoured
// it, which is the same class of per-backend divergence the shared policy was written for.
std::wstring DeclaredMaterialId(const SceneComponentDefinition& component, const WhaleSceneRuntime& runtime) {
    if (const auto* current = runtime.GetProperty(PropertyAddress{component.id, L"materialId"}))
        if (const auto* id = std::get_if<std::wstring>(current)) return *id;
    if (const auto* property = FindDefinitionProperty(component, L"materialId")) {
        if (property->type == PropertyType::String) {
            if (const auto* id = std::get_if<std::wstring>(&property->defaultValue)) return *id;
        }
    }
    return {};
}

Color4 ReadColor(const PropertyValue* value, Color4 fallback) {
    const auto* color = value ? std::get_if<Color4>(value) : nullptr;
    return color ? *color : fallback;
}

Vec2 ReadVec2(const PropertyValue* value, Vec2 fallback) {
    const auto* vector = value ? std::get_if<Vec2>(value) : nullptr;
    if (!vector || !std::isfinite(vector->x) || !std::isfinite(vector->y)) return fallback;
    return *vector;
}

double ReadFloat(const PropertyValue* value, double fallback) {
    const auto* number = value ? std::get_if<double>(value) : nullptr;
    return number && std::isfinite(*number) ? *number : fallback;
}

std::int64_t ReadInt(const PropertyValue* value, std::int64_t fallback) {
    const auto* integer = value ? std::get_if<std::int64_t>(value) : nullptr;
    return integer ? *integer : fallback;
}

std::wstring ReadString(const PropertyValue* value, std::wstring fallback = {}) {
    const auto* text = value ? std::get_if<std::wstring>(value) : nullptr;
    return text ? *text : std::move(fallback);
}

DWRITE_TEXT_ALIGNMENT TextAlignment(std::wstring_view value) noexcept {
    if (value == L"center") return DWRITE_TEXT_ALIGNMENT_CENTER;
    if (value == L"right" || value == L"trailing") return DWRITE_TEXT_ALIGNMENT_TRAILING;
    return DWRITE_TEXT_ALIGNMENT_LEADING;
}

DWRITE_PARAGRAPH_ALIGNMENT ParagraphAlignment(std::wstring_view value) noexcept {
    if (value == L"center") return DWRITE_PARAGRAPH_ALIGNMENT_CENTER;
    if (value == L"bottom" || value == L"far") return DWRITE_PARAGRAPH_ALIGNMENT_FAR;
    return DWRITE_PARAGRAPH_ALIGNMENT_NEAR;
}

DWRITE_FONT_WEIGHT FontWeight(std::int64_t value) noexcept {
    return static_cast<DWRITE_FONT_WEIGHT>(std::clamp<std::int64_t>(value, 100, 999));
}

struct NodeTransformState {
    Vec2 position{};
    Vec2 scale{1.0, 1.0};
    double rotationDegrees{};
    double opacity{1.0};
    // WALL-01 锚点:旋转/缩放支点(节点盒内归一化)。缺省 (0.5,0.5) = 画布中心,
    // 即改动前的行为。hasAnchorPivot 只在显式 anchor 偏离默认时为真,让默认路径
    // 与改动前逐位一致(见 LocalTransformMatrix 的双分支)。
    Vec2 anchor{kDefaultAnchorX, kDefaultAnchorY};
    bool hasAnchorPivot{false};
};

NodeTransformState ReadTransformState(
    const SceneNodeDefinition& node,
    const WhaleSceneRuntime& runtime) noexcept {
    NodeTransformState state;
    const auto* transform = FindTransform(node);
    if (!transform) return state;

    state.position = ReadVec2(runtime.GetProperty(PropertyAddress{transform->id, L"position"}), state.position);
    state.scale = ReadVec2(runtime.GetProperty(PropertyAddress{transform->id, L"scale"}), state.scale);
    state.rotationDegrees = ReadFloat(runtime.GetProperty(PropertyAddress{transform->id, L"rotation"}), state.rotationDegrees);
    state.opacity = ReadFloat(runtime.GetProperty(PropertyAddress{transform->id, L"opacity"}), state.opacity);
    // anchor 属性缺省/非法时 NormalizeAnchor 回退默认(逐分量),与自由属性的
    // 宽容风格一致;只有显式偏离 (0.5,0.5) 才走锚点偏移路径。
    state.anchor = NormalizeAnchor(
        ReadVec2(runtime.GetProperty(PropertyAddress{transform->id, L"anchor"}), kDefaultAnchor));
    state.hasAnchorPivot = state.anchor.x != kDefaultAnchorX || state.anchor.y != kDefaultAnchorY;
    const Vec2 parallaxDepth = ReadVec2(
        runtime.GetProperty(PropertyAddress{transform->id, L"parallaxDepth"}), {});
    if (parallaxDepth.x != 0.0 || parallaxDepth.y != 0.0) {
        const double pointerX = ReadFloat(runtime.GetInput(inputbus::kPointerX), 0.5);
        const double pointerY = ReadFloat(runtime.GetInput(inputbus::kPointerY), 0.5);
        state.position = ApplyPointerParallax(state.position, parallaxDepth, pointerX, pointerY);
    }

    state.position.x = std::clamp(state.position.x, -1000000.0, 1000000.0);
    state.position.y = std::clamp(state.position.y, -1000000.0, 1000000.0);
    state.scale.x = std::clamp(state.scale.x, -64.0, 64.0);
    state.scale.y = std::clamp(state.scale.y, -64.0, 64.0);
    state.rotationDegrees = std::fmod(state.rotationDegrees, 360.0);
    state.opacity = std::clamp(state.opacity, 0.0, 1.0);
    return state;
}

D2D1_MATRIX_3X2_F LocalTransformMatrix(const NodeTransformState& transform, const D2D1_SIZE_F& size) noexcept {
    // WALL-01 锚点:支点 = size*0.5 + AnchorOffset = size*anchor。默认路径
    // (无显式 anchor,或显式 (0.5,0.5))保持改动前的 size*0.5f 表达式逐位不变 ——
    // 这是"默认零差异"的硬要求,所以先算默认、有显式 anchor 才走偏移。
    const Vec2 anchorOffset = AnchorOffset(size.width, size.height, transform.anchor);
    const float pivotX = transform.hasAnchorPivot
        ? size.width * 0.5f + static_cast<float>(anchorOffset.x)
        : size.width * 0.5f;
    const float pivotY = transform.hasAnchorPivot
        ? size.height * 0.5f + static_cast<float>(anchorOffset.y)
        : size.height * 0.5f;
    const D2D1_POINT_2F center = D2D1::Point2F(pivotX, pivotY);
    return D2D1::Matrix3x2F::Scale(static_cast<float>(transform.scale.x), static_cast<float>(transform.scale.y), center) *
           D2D1::Matrix3x2F::Rotation(static_cast<float>(transform.rotationDegrees), center) *
           D2D1::Matrix3x2F::Translation(static_cast<float>(transform.position.x), static_cast<float>(transform.position.y));
}

D2D1_MATRIX_3X2_F ResolveNodeTransform(
    const SceneDefinition& scene,
    const SceneNodeDefinition& node,
    const WhaleSceneRuntime& runtime,
    const D2D1_SIZE_F& size) noexcept {
    D2D1_MATRIX_3X2_F matrix = D2D1::Matrix3x2F::Identity();
    const SceneNodeDefinition* current = &node;
    for (std::size_t depth = 0; current && depth <= scene.nodes.size(); ++depth) {
        matrix = matrix * LocalTransformMatrix(ReadTransformState(*current, runtime), size);
        if (current->parentId.empty()) break;
        current = WhaleSceneModel::FindNode(scene, current->parentId);
    }
    return matrix;
}

double ResolveNodeOpacity(
    const SceneDefinition& scene,
    const SceneNodeDefinition& node,
    const WhaleSceneRuntime& runtime) noexcept {
    double opacity = 1.0;
    const SceneNodeDefinition* current = &node;
    for (std::size_t depth = 0; current && depth <= scene.nodes.size(); ++depth) {
        opacity *= ReadTransformState(*current, runtime).opacity;
        if (current->parentId.empty()) break;
        current = WhaleSceneModel::FindNode(scene, current->parentId);
    }
    return std::clamp(opacity, 0.0, 1.0);
}

D2D1_COLOR_F ToD2D(Color4 color, double opacity = 1.0) {
    auto clamp = [](double value) { return static_cast<float>(std::clamp(value, 0.0, 1.0)); };
    return D2D1::ColorF(clamp(color.r), clamp(color.g), clamp(color.b), clamp(color.a * opacity));
}

bool WriteTextFile(const fs::path& path, std::string_view text) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(text.data(), static_cast<std::streamsize>(text.size()));
    return static_cast<bool>(output);
}

// Fraction of this pixel that the sprite covers, derived from the blue channel.
//
// Why coverage instead of "is any channel above 8": the sprite is drawn over a black
// clear, so the result at each pixel is the sprite colour scaled by its own coverage.
// A point on the antialiased edge of the rounded corner has non-zero coverage, and
// BlueChannel > 8 is exactly what that looks like. The DIAG run showed this precisely:
//
//   DIAG centre       (32,32) BGRA = 204,102, 51   -> coverage 1.000
//   DIAG inner corner (17,17) BGRA =  19, 10,  5   -> coverage 0.093
//
// (17,17) is 1.07px outside the corner arc — squarely inside the antialiasing band, so
// it legitimately has ~9% coverage. The original assertion asked for "no colour" there
// and could never be satisfied by a correct renderer. Measuring coverage lets the
// assertion say what it actually means: this point should be essentially uncovered.
//
// Returns NaN when the pixel cannot be read, so callers cannot mistake a read failure
// for a coverage of zero.
double PixelCoverage(IWICBitmap* bitmap, UINT x, UINT y) {
    if (!bitmap) return std::numeric_limits<double>::quiet_NaN();
    WICRect rect{0, 0, 64, 64};
    ComPtr<IWICBitmapLock> lock;
    if (FAILED(bitmap->Lock(&rect, WICBitmapLockRead, lock.GetAddressOf())))
        return std::numeric_limits<double>::quiet_NaN();
    UINT stride = 0;
    UINT bytes = 0;
    BYTE* data = nullptr;
    if (FAILED(lock->GetStride(&stride)) || FAILED(lock->GetDataPointer(&bytes, &data)) || !data)
        return std::numeric_limits<double>::quiet_NaN();
    const std::size_t offset = static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(x) * 4u;
    if (offset + 3u >= bytes) return std::numeric_limits<double>::quiet_NaN();
    // The SelfTest sprites are solid blue-dominant colours, so the blue channel carries
    // the signal. Dividing by the SelfTest's own max blue value keeps this a ratio
    // rather than an absolute, and the assertion thresholds below are fractions.
    const double blue = data[offset];
    return std::clamp(blue / 204.0, 0.0, 1.0);  // 204 = round(0.8 * 255)
}

// Reads one positional channel of one pixel. The target's WIC bitmap is
// 32bppPBGRA, so index 0 is blue, 1 green, 2 red, 3 alpha — the texture assertions
// index it in that order, and a swap would look exactly like a renderer colour bug.
UINT32 PixelChannel(IWICBitmap* bitmap, UINT x, UINT y, UINT channel) {
    if (!bitmap) return 0;
    WICRect rect{0, 0, 64, 64};
    ComPtr<IWICBitmapLock> lock;
    if (FAILED(bitmap->Lock(&rect, WICBitmapLockRead, lock.GetAddressOf()))) return 0;
    UINT stride = 0;
    UINT bytes = 0;
    BYTE* data = nullptr;
    if (FAILED(lock->GetStride(&stride)) || FAILED(lock->GetDataPointer(&bytes, &data)) || !data) return 0;
    const std::size_t offset = static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(x) * 4u;
    if (offset + channel >= bytes) return 0;
    return data[offset + channel];
}

// Writes a 2x2 flat-colour PNG for the textured-sprite fixture. 2x2 because the
// destination rect is far larger, which is the upscale case a brush has to survive.
//
// Written rather than checked in for two reasons: a stray test image in the package
// tree would itself be an asset the asset database must know about, and a malformed
// image should fail inside the loader under test rather than in packaging.
bool WriteSelfTestPng(IWICImagingFactory* factory, const fs::path& path, const UINT8 (&bgra)[4]) {
    if (!factory) return false;
    ComPtr<IWICBitmap> bitmap;
    if (FAILED(factory->CreateBitmap(2, 2, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, bitmap.GetAddressOf())))
        return false;
    WICRect rect{0, 0, 2, 2};
    ComPtr<IWICBitmapLock> lock;
    if (FAILED(bitmap->Lock(&rect, WICBitmapLockWrite, lock.GetAddressOf()))) return false;
    UINT stride = 0;
    UINT bytes = 0;
    BYTE* data = nullptr;
    if (FAILED(lock->GetStride(&stride)) || FAILED(lock->GetDataPointer(&bytes, &data)) || !data) return false;
    // PBGRA with alpha 255 means premultiplying is the identity, so the written bytes
    // are the literal colour.
    for (UINT y = 0; y < 2; ++y) {
        for (UINT x = 0; x < 2; ++x) {
            BYTE* pixel = data + static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(x) * 4u;
            pixel[0] = bgra[0];
            pixel[1] = bgra[1];
            pixel[2] = bgra[2];
            pixel[3] = bgra[3];
        }
    }
    lock.Reset();

    ComPtr<IWICStream> stream;
    if (FAILED(factory->CreateStream(stream.GetAddressOf()))) return false;
    if (FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))) return false;
    ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.GetAddressOf()))) return false;
    if (FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))) return false;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> options;
    if (FAILED(encoder->CreateNewFrame(frame.GetAddressOf(), options.GetAddressOf()))) return false;
    if (FAILED(frame->Initialize(nullptr))) return false;
    if (FAILED(frame->SetSize(2, 2))) return false;
    if (FAILED(frame->WriteSource(bitmap.Get(), nullptr))) return false;
    if (FAILED(frame->Commit())) return false;
    return SUCCEEDED(encoder->Commit());
}

bool WriteSelfTestQuadrantPng(IWICImagingFactory* factory, const fs::path& path) {
    if (!factory) return false;
    ComPtr<IWICBitmap> bitmap;
    if (FAILED(factory->CreateBitmap(2, 2, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, bitmap.GetAddressOf())))
        return false;
    WICRect rect{0, 0, 2, 2};
    ComPtr<IWICBitmapLock> lock;
    if (FAILED(bitmap->Lock(&rect, WICBitmapLockWrite, lock.GetAddressOf()))) return false;
    UINT stride = 0;
    UINT bytes = 0;
    BYTE* data = nullptr;
    if (FAILED(lock->GetStride(&stride)) || FAILED(lock->GetDataPointer(&bytes, &data)) || !data) return false;

    constexpr UINT8 pixels[2][2][4] = {
        {{0x00, 0x00, 0xFF, 0xFF}, {0x00, 0xFF, 0x00, 0xFF}},
        {{0xFF, 0x00, 0x00, 0xFF}, {0xFF, 0xFF, 0xFF, 0xFF}},
    };
    for (UINT y = 0; y < 2; ++y) {
        for (UINT x = 0; x < 2; ++x) {
            BYTE* pixel = data + static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(x) * 4u;
            for (UINT channel = 0; channel < 4; ++channel) pixel[channel] = pixels[y][x][channel];
        }
    }
    lock.Reset();

    ComPtr<IWICStream> stream;
    if (FAILED(factory->CreateStream(stream.GetAddressOf()))) return false;
    if (FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))) return false;
    ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.GetAddressOf()))) return false;
    if (FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))) return false;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> options;
    if (FAILED(encoder->CreateNewFrame(frame.GetAddressOf(), options.GetAddressOf()))) return false;
    if (FAILED(frame->Initialize(nullptr))) return false;
    if (FAILED(frame->SetSize(2, 2))) return false;
    if (FAILED(frame->WriteSource(bitmap.Get(), nullptr))) return false;
    if (FAILED(frame->Commit())) return false;
    return SUCCEEDED(encoder->Commit());
}

} // namespace

struct WhaleSceneD2DRenderer::Impl {
    ID2D1RenderTarget* target{};
    LoadedWhaleContentPackage package;
    ContentDefinition contentDefinition;
    SceneRuntimeDefinition definition;
    WhaleAssetDatabase assets;
    WhaleSceneRuntime runtime;
    ContentDataValues hostData;
    ComPtr<ID2D1SolidColorBrush> brush;
    ComPtr<IDWriteFactory> dwrite;
    WhalePackageFontBundle packageFonts;
    // Keyed by asset id, not by path: the asset id is what the scene names, and two
    // components naming the same asset must share one bitmap.
    //
    // An ID2D1Bitmap is bound to the render target that created it, so this cache
    // cannot outlive either one. Reset() drops it, and Load() calls Reset() first,
    // which is also the path the hosts take when D2D reports D2DERR_RECREATE_TARGET.
    std::unordered_map<std::wstring, ComPtr<ID2D1Bitmap>> spriteTextures;
    D2D1_SIZE_F wallpaperCanvasSize{};
    bool wallpaperCanvasResolved{};
    std::wstring lastError;
    std::uint64_t lastRenderedGeneration{};
    bool loaded{};

    bool Load(const fs::path& packageRoot, ID2D1RenderTarget* nextTarget, std::wstring* error) {
        Reset();
        if (!nextTarget) return Error(error, L"Whale Scene D2D target is null.");
        target = nextTarget;

        if (!WhaleContentPackage::Load(packageRoot, &package, &lastError)) return Error(error, lastError);
        if (package.manifest.runtime != ContentRuntimeKind::Scene)
            return Error(error, L"Whale Scene D2D renderer requires a scene-runtime content package.");
        if (!WhaleContentDefinitionLoader::FromPackage(package, &contentDefinition, &lastError)) return Error(error, lastError);
        if (!WhaleSceneSerializer::DeserializePackage(package, &definition, &lastError)) return Error(error, lastError);
        // A 3D scene is valid content — the model validator accepts it, and the whole
        // point of the B-4 declaration layer was to give a renderer something precise to
        // implement against. This backend has no projection, no depth buffer and no mesh
        // loader, so it cannot honour lights, fog, mesh assets or the third axis.
        //
        // The validation layer already refuses the mirror-image case (lights/fog declared
        // without spatial:3d), but nothing on the render path refused the 3D scene itself
        // — so a hand-placed package would load here and draw as a flat 2D scene with
        // every light silently ignored. That is the failure DESIGN_BASELINE §10 names, and
        // the skill already tells authors not to produce it; the renderer has to say it too.
        //
        // The hosts degrade to a built-in wallpaper on a Load failure, so this surfaces as
        // a visible one rather than a desktop with a missing glow.
        if (definition.scene.spatial == SceneSpatialMode::ThreeD) {
            return Error(error,
                L"This package declares spatial:3d, which the D2D backend cannot render. "
                L"Lights, fog, mesh assets and the third axis are not implemented; the D3D11 "
                L"backend is the planned home for 3D. Declare spatial:2d, or use the D3D11 backend. "
                L"(scene " + definition.scene.id + L")");
        }
        if (SceneUsesVideoRenderer(definition.scene)) {
            return Error(error,
                L"This package declares a visible VideoRenderer, which requires the D3D11 video "
                L"texture pipeline and cannot render in the D2D backend. Render with D3D11. "
                L"(scene " + definition.scene.id + L")");
        }
        // Same rule for post-processing: the D3D11 backend compiles and runs up to 8
        // effect passes, this one has no pixel-shader stage at all. Before this check
        // a package could declare blur/glow/bloom, load cleanly here and draw with
        // every effect silently dropped — the author sees a package that "works" and
        // a desktop that looks nothing like the preview. Naming the unsupported
        // capability is the difference between a documented backend limit and a bug.
        //
        // Only *enabled* effects count: a disabled entry produces no pixels on either
        // backend, so refusing it would reject packages the D3D11 path also ignores.
        for (const auto& pass : definition.postProcesses) {
            if (!pass.enabled) continue;
            return Error(error,
                L"This package declares an enabled postProcess (" + pass.id +
                L", effect=" + std::to_wstring(static_cast<int>(pass.effect)) +
                L"), which the D2D backend cannot render: it has no pixel-shader stage. "
                L"The D3D11 backend implements it. Remove postProcesses, disable them, "
                L"or use the D3D11 backend. (scene " + definition.scene.id + L")");
        }
        if (!assets.Build(package.root, definition, &lastError)) return Error(error, lastError);
        if (!runtime.Initialize(definition, &lastError)) return Error(error, lastError);
        if (FAILED(target->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White), brush.GetAddressOf())))
            return Error(error, L"Cannot create Whale Scene D2D brush.");
        if (FAILED(DWriteCreateFactory(
                DWRITE_FACTORY_TYPE_SHARED,
                __uuidof(IDWriteFactory),
                reinterpret_cast<IUnknown**>(dwrite.GetAddressOf()))))
            return Error(error, L"Cannot create DirectWrite factory for Whale Scene text.");
        if (!packageFonts.Build(dwrite.Get(), definition.scene, assets, &lastError))
            return Error(error, lastError);

        lastRenderedGeneration = runtime.State().generation;
        loaded = true;
        lastError.clear();
        if (error) error->clear();
        return true;
    }

    bool AdvanceClock(double timeSeconds, std::wstring* error) {
        std::wstring runtimeError;
        if (WhaleSceneRuntimeModel::FindInput(definition, kFrameTimeInput)) {
            if (!runtime.SetInput(kFrameTimeInput, timeSeconds, &runtimeError)) return Error(error, runtimeError);
        } else if (!runtime.AdvanceTimeline(timeSeconds, &runtimeError)) {
            return Error(error, runtimeError);
        }
        return true;
    }

    bool DrawTextComponent(
        const SceneNodeDefinition& node,
        const SceneComponentDefinition& component,
        const ContentDataSnapshot& data,
        const D2D1_SIZE_F& size,
        const D2D1_MATRIX_3X2_F& hostTransform,
        bool* drew,
        std::wstring* error) {
        const std::wstring source = ReadString(runtime.GetProperty(PropertyAddress{component.id, L"value"}));
        if (source.empty()) return true;

        std::wstring text = source;
        if (source.find(L"{{") != std::wstring::npos) {
            if (!WhaleContentDataBinding::ResolveTemplate(contentDefinition, data, source, &text, &lastError))
                return Error(error, lastError);
        }

        const double fontSize = std::clamp(ReadFloat(runtime.GetProperty(PropertyAddress{component.id, L"fontSize"}), 24.0), 1.0, 512.0);
        const Color4 color = ReadColor(runtime.GetProperty(PropertyAddress{component.id, L"color"}), Color4{1.0, 1.0, 1.0, 1.0});
        const double opacity = std::clamp(
            ReadFloat(runtime.GetProperty(PropertyAddress{component.id, L"opacity"}), 1.0) * ResolveNodeOpacity(definition.scene, node, runtime),
            0.0, 1.0);
        const std::wstring align = ReadString(runtime.GetProperty(PropertyAddress{component.id, L"align"}), L"left");
        const std::wstring verticalAlign = ReadString(runtime.GetProperty(PropertyAddress{component.id, L"verticalAlign"}), L"top");
        const std::wstring requestedFamily = ReadString(runtime.GetProperty(PropertyAddress{component.id, L"fontFamily"}), L"");
        const auto weight = FontWeight(ReadInt(runtime.GetProperty(PropertyAddress{component.id, L"fontWeight"}), 400));

        std::wstring fontAssetId;
        {
            const PropertyValue* fontAssetVal = runtime.GetProperty(PropertyAddress{component.id, L"fontAsset"});
            if (!fontAssetVal) {
                if (const auto* declared = FindDefinitionProperty(component, L"fontAsset"))
                    fontAssetVal = &declared->defaultValue;
            }
            if (const auto* ref = fontAssetVal ? std::get_if<AssetReference>(fontAssetVal) : nullptr) {
                fontAssetId = ref->id;
            }
        }

        IDWriteFontCollection* fontCollection = nullptr;
        std::wstring fontFamily;
        if (!packageFonts.ResolveForText(fontAssetId, requestedFamily, &fontCollection, &fontFamily, &lastError))
            return Error(error, lastError);

        ComPtr<IDWriteTextFormat> format;
        HRESULT formatResult = dwrite->CreateTextFormat(
            fontFamily.c_str(), fontCollection, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            static_cast<float>(fontSize), L"zh-CN", format.GetAddressOf());
        if (FAILED(formatResult) && !fontCollection && fontFamily != L"Segoe UI") {
            format.Reset();
            formatResult = dwrite->CreateTextFormat(
                L"Segoe UI", nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                static_cast<float>(fontSize), L"zh-CN", format.GetAddressOf());
        }
        if (FAILED(formatResult) || !format)
            return Error(error, L"Cannot create DirectWrite text format for Scene TextRenderer.");

        format->SetTextAlignment(TextAlignment(align));
        format->SetParagraphAlignment(ParagraphAlignment(verticalAlign));
        format->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        brush->SetColor(ToD2D(color, opacity));

        const auto sceneTransform = ResolveNodeTransform(definition.scene, node, runtime, size);
        target->SetTransform(sceneTransform * hostTransform);
        target->DrawText(
            text.c_str(), static_cast<UINT32>(text.size()), format.Get(),
            D2D1::RectF(0.0f, 0.0f, size.width, size.height), brush.Get(),
            D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);
        target->SetTransform(hostTransform);
        if (drew) *drew = true;
        return true;
    }

    // A SpriteRenderer names its image with a `texture` asset reference. An empty or
    // absent reference is not an error: it means "solid colour", which is what the
    // renderer could always do. A present reference that does not resolve is an error,
    // and the checks repeat WhaleSceneModel::Validate on purpose — that validator
    // already rejects all three, so these can only fire for a package loaded through a
    // path that did not run it. Either way the outcome has to be a message rather than
    // a silently blank rectangle.
    // The sprite's `texture` assetReference, resolved the same way the draw path resolves
    // it — live value first, declared default second — but without decoding anything.
    // Shared by the draw path and by the material policy, which only needs the id.
    const AssetReference* ResolveTextureReference(const SceneComponentDefinition& component) const {
        const auto* value = runtime.GetProperty(PropertyAddress{component.id, L"texture"});
        if (!value) {
            if (const auto* declared = FindDefinitionProperty(component, L"texture"))
                value = &declared->defaultValue;
        }
        if (!value) return nullptr;
        const auto* reference = std::get_if<AssetReference>(value);
        if (!reference || reference->id.empty()) return nullptr;
        return reference;
    }

    bool ResolveSpriteTexture(
        const SceneComponentDefinition& component,
        ID2D1Bitmap** bitmap,
        std::wstring* error) {
        *bitmap = nullptr;

        const auto* value = runtime.GetProperty(PropertyAddress{component.id, L"texture"});
        if (!value) {
            if (const auto* declared = FindDefinitionProperty(component, L"texture"))
                value = &declared->defaultValue;
        }
        const auto* reference = value ? std::get_if<AssetReference>(value) : nullptr;
        if (!reference || reference->id.empty()) return true;

        if (const auto cached = spriteTextures.find(reference->id); cached != spriteTextures.end()) {
            *bitmap = cached->second.Get();
            return true;
        }

        const auto* asset = assets.Find(reference->id);
        if (!asset) return Error(error, L"SpriteRenderer texture asset is missing from the package: " + reference->id);
        if (asset->type != AssetType::Image)
            return Error(error, L"SpriteRenderer texture must reference an Image asset: " + reference->id);

        std::wstring loadError;
        ComPtr<ID2D1Bitmap> decoded;
        if (!WhaleD2DTextureLoader::LoadImageW(target, asset->resolvedPath, decoded.GetAddressOf(), &loadError))
            return Error(error, loadError);
        *bitmap = decoded.Get();
        spriteTextures.emplace(reference->id, std::move(decoded));
        return true;
    }

    D2D1_SIZE_F ResolveWallpaperCanvasSize(const D2D1_SIZE_F& targetSize, std::wstring* error) {
        if (definition.profile != RuntimeProfile::Wallpaper) return targetSize;
        if (wallpaperCanvasResolved) {
            return wallpaperCanvasSize.width > 0.0f && wallpaperCanvasSize.height > 0.0f
                ? wallpaperCanvasSize
                : targetSize;
        }

        wallpaperCanvasResolved = true;
        wallpaperCanvasSize = {};

        // Canonical wallpaper coordinates need a stable authored canvas. The migrated
        // built-ins all carry a full-canvas background sprite whose bitmap dimensions
        // are the frozen legacy design_width/design_height. Using the target monitor
        // size as the scene coordinate space breaks the migration math on every aspect
        // ratio other than the authored one.
        for (const auto& node : definition.scene.nodes) {
            const bool backgroundNode =
                node.name == L"background" ||
                node.id == L"node://layer/background" ||
                node.id.find(L"/background") != std::wstring::npos;
            if (!backgroundNode) continue;

            for (const auto& component : node.components) {
                if (component.kind != ComponentKind::SpriteRenderer) continue;
                ID2D1Bitmap* bitmap = nullptr;
                if (!ResolveSpriteTexture(component, &bitmap, error)) return targetSize;
                if (!bitmap) continue;
                const D2D1_SIZE_U pixels = bitmap->GetPixelSize();
                if (pixels.width == 0 || pixels.height == 0) continue;
                wallpaperCanvasSize = D2D1::SizeF(
                    static_cast<float>(pixels.width),
                    static_cast<float>(pixels.height));
                return wallpaperCanvasSize;
            }
        }

        // A wallpaper with no full-canvas background is still valid content. Such
        // scenes keep target-relative coordinates rather than guessing a design size
        // from an icon-sized texture.
        return targetSize;
    }

    static D2D1_MATRIX_3X2_F CoverCanvasTransform(
        const D2D1_SIZE_F& canvas,
        const D2D1_SIZE_F& targetSize) noexcept {
        const float safeCanvasWidth = std::max(1.0f, canvas.width);
        const float safeCanvasHeight = std::max(1.0f, canvas.height);
        const float scale = std::max(
            targetSize.width / safeCanvasWidth,
            targetSize.height / safeCanvasHeight);
        const float offsetX = (targetSize.width - safeCanvasWidth * scale) * 0.5f;
        const float offsetY = (targetSize.height - safeCanvasHeight * scale) * 0.5f;
        return D2D1::Matrix3x2F::Scale(scale, scale) *
               D2D1::Matrix3x2F::Translation(offsetX, offsetY);
    }

    bool DrawSpriteComponent(
        const SceneNodeDefinition& node,
        const SceneComponentDefinition& component,
        const D2D1_SIZE_F& size,
        const D2D1_MATRIX_3X2_F& hostTransform,
        bool* drew,
        std::wstring* error) {
        ID2D1Bitmap* texture = nullptr;

        // Which of the two ways to reach a texture this sprite is using, and whether it is
        // drawable here at all. This is the same rule the D3D11 backend applies, with
        // `backendHasShaderPath` false; while each backend carried its own copy, a
        // textured sprite with no materialId drew here and failed to *load* on D3D11 —
        // WhaleCloud, the only fully populated wallpaper in the repository.
        //
        // The sprite's materialId as *declared*, which may legitimately be empty. Empty is
        // meaningful: with no materialId the policy applies the shared "scene's first
        // builtin" fallback. The declared id is handed in separately so that an id naming
        // *nothing* stays an error instead of being quietly replaced by that fallback.
        const std::wstring declaredMaterialId = DeclaredMaterialId(component, runtime);

        SpriteMaterialInput input;
        input.materialId = declaredMaterialId;
        // The scene's materials, not a pre-resolved pointer. The policy owns the lookup
        // (including the "scene's first builtin" fallback for a sprite that declares no
        // materialId) precisely so that this backend and the D3D11 one cannot resolve the
        // same content to different materials — which is what they did before.
        input.sceneMaterials = &definition.materials;
        input.componentId = component.id;
        // The id, not the decoded bitmap: this decision is about what the author asked
        // for, and asking needs no WIC work.
        if (const auto* reference = ResolveTextureReference(component)) input.textureAssetId = reference->id;

        const MaterialDefinition* material = nullptr;
        SpriteDrawPath path = SpriteDrawPath::SolidColor;
        if (!ResolveSpriteDrawPath(input, /*backendHasShaderPath=*/false, &material, &path, error))
            return false;

        // With no shader path the policy can only have returned these two, so a sprite it
        // refused (a programmable material here, nothing to draw) has already returned
        // false above. Skipping instead would surface only as the scene-level "no
        // D2D-renderable component" further down, which names neither the component nor
        // the reason.
        const bool drawTextured = path == SpriteDrawPath::SpriteTexture;
        if (drawTextured && !ResolveSpriteTexture(component, &texture, error)) return false;

        // WE-A2: A plain ID2D1RenderTarget only supports SRC_OVER (normal). Refuse non-normal
        // blend modes explicitly instead of silently rendering the wrong composite.
        {
            const PropertyValue* blendValue = runtime.GetProperty(PropertyAddress{component.id, L"blendMode"});
            if (!blendValue) {
                if (const auto* declared = FindDefinitionProperty(component, L"blendMode"))
                    blendValue = &declared->defaultValue;
            }
            if (blendValue) {
                const auto* text = std::get_if<std::wstring>(blendValue);
                SpriteBlendMode blendMode = SpriteBlendMode::Normal;
                if (!text || !ParseSpriteBlendMode(*text, &blendMode)) {
                    return Error(error,
                        L"SpriteRenderer blendMode is invalid (component " + component.id + L").");
                }
                if (blendMode != SpriteBlendMode::Normal) {
                    return Error(error,
                        L"SpriteRenderer blendMode \"" + std::wstring(SpriteBlendModeKey(blendMode)) +
                        L"\" is not supported in the D2D backend: render this scene with the D3D11 "
                        L"backend, or use normal blendMode. (component " + component.id + L")");
                }
            }
        }

        // WE-A3: Layer mask textures sample t1 (WhaleMaskTexture) in D3D11. Refuse explicitly
        // in D2D rather than silently drawing an unmasked sprite.
        {
            const PropertyValue* maskValue = runtime.GetProperty(PropertyAddress{component.id, L"maskTexture"});
            if (!maskValue) {
                if (const auto* declared = FindDefinitionProperty(component, L"maskTexture"))
                    maskValue = &declared->defaultValue;
            }
            if (maskValue) {
                const auto* reference = std::get_if<AssetReference>(maskValue);
                if (reference && !reference->id.empty()) {
                    return Error(error,
                        L"SpriteRenderer maskTexture is not supported in the D2D backend: render this "
                        L"scene with the D3D11 backend, or clear maskTexture. (component " + component.id + L")");
                }
            }
        }

        // WE-B3/B4: 2.5D sprite shader effects (depthParallax, waterFlow, ripple, foliageSway)
        // execute in D3D11 pixel shaders. Refuse explicitly in D2D rather than silently dropping.
        {
            const PropertyValue* effectValue = runtime.GetProperty(PropertyAddress{component.id, L"effect"});
            if (!effectValue) {
                if (const auto* declared = FindDefinitionProperty(component, L"effect"))
                    effectValue = &declared->defaultValue;
            }
            if (effectValue) {
                const auto* text = std::get_if<std::wstring>(effectValue);
                SpriteEffectKind effectKind = SpriteEffectKind::None;
                if (!text || !ParseSpriteEffectKind(*text, &effectKind)) {
                    return Error(error,
                        L"SpriteRenderer effect is invalid (component " + component.id + L").");
                }
                if (effectKind != SpriteEffectKind::None) {
                    return Error(error,
                        L"SpriteRenderer effect \"" + std::wstring(SpriteEffectKindKey(effectKind)) +
                        L"\" is not supported in the D2D backend: render this scene with the D3D11 "
                        L"backend, or set effect to none. (component " + component.id + L")");
                }
            }
        }

        // The material colour is read on *both* paths, not just the solid one: a solidColor
        // material alongside a texture tints the image, which is what WhaleObjectColor does
        // on the D3D11 side. Restricting it to SolidColor here would silently stop
        // honouring a colour that used to be honoured.
        const bool applyMaterialColor =
            material != nullptr && material->model == MaterialModel::Builtin &&
            material->builtinName == L"solidColor";

        Color4 color{1.0, 1.0, 1.0, 1.0};
        if (applyMaterialColor) {
            if (const auto* materialColor = FindMaterialProperty(*material, L"color"))
                color = ReadColor(&materialColor->defaultValue, color);
        }

        const auto tint = ReadColor(runtime.GetProperty(PropertyAddress{component.id, L"tint"}), Color4{1.0, 1.0, 1.0, 1.0});
        color.r *= tint.r;
        color.g *= tint.g;
        color.b *= tint.b;
        color.a *= tint.a;

        const double spriteOpacity = ReadFloat(runtime.GetProperty(PropertyAddress{component.id, L"opacity"}), 1.0);
        const double nodeOpacity = ResolveNodeOpacity(definition.scene, node, runtime);
        const double maxCornerRadius = static_cast<double>(std::min(size.width, size.height)) * 0.5;
        const double cornerRadius = std::clamp(
            ReadFloat(runtime.GetProperty(PropertyAddress{component.id, L"cornerRadius"}), 0.0),
            0.0,
            maxCornerRadius);

        const auto sceneTransform = ResolveNodeTransform(definition.scene, node, runtime, size);
        target->SetTransform(sceneTransform * hostTransform);
        const auto rect = D2D1::RectF(0.0f, 0.0f, size.width, size.height);

        if (texture) {
            // A bitmap brush rather than DrawBitmap, for one concrete reason: DrawBitmap
            // has no rounded rect at all, so cornerRadius would have to silently stop
            // working the moment a sprite gains a texture. A brush goes through exactly
            // the same FillRectangle / FillRoundedRectangle calls as the solid colour,
            // so opacity and cornerRadius behave identically whether or not the sprite
            // has an image.
            //
            // Tint is the one thing this path cannot carry, and it is refused rather
            // than partly applied. ID2D1BitmapBrush has no colour member — SetColor
            // belongs to ID2D1SolidColorBrush, and the brush interface itself only
            // offers opacity and transform — and a plain ID2D1RenderTarget has neither a
            // blend-mode setter nor the ID2D1DeviceContext effect API that could
            // multiply the image. There is no one-pass way to colour a bitmap here.
            //
            // The tempting workarounds were each rejected for a stated reason, not out
            // of caution:
            //   * Re-decoding the bitmap per tint needs a cache keyed on the tint, and
            //     tint is animatable — an animated tint on a full-screen texture turns
            //     into one decode per frame.
            //   * PushLayer with an opacity brush can carry tint.alpha, never RGB.
            //   * Ignoring the RGB part draws the wrong colour with no signal, which is
            //     the failure DESIGN_BASELINE §10 warns about.
            // If the 2D backend ever renders through an ID2D1DeviceContext this
            // restriction lifts; until then an explicit non-white tint on a textured
            // sprite is a hard error that names the component.
            if (tint.r != 1.0 || tint.g != 1.0 || tint.b != 1.0) {
                return Error(error,
                    L"SpriteRenderer tint is not supported on a textured sprite in the D2D backend: clear the "
                    L"component's tint to draw the image as authored. (component " + component.id + L")");
            }
            ComPtr<ID2D1BitmapBrush> textured;
            const auto brushProperties = D2D1::BitmapBrushProperties(
                D2D1_EXTEND_MODE_CLAMP, D2D1_EXTEND_MODE_CLAMP, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            if (FAILED(target->CreateBitmapBrush(texture, brushProperties, textured.GetAddressOf())))
                return Error(error, L"Cannot create Whale Scene D2D bitmap brush.");

            // A sprite fills the whole local scene canvas; its Transform then places
            // that canvas-sized quad into the authored layer box. The bitmap therefore
            // has to map its *entire* pixel rectangle onto the local canvas first.
            // Leaving the brush at the D2D default 1:1 mapping makes CLAMP repeat the
            // last source row/column when a monitor is larger than the source image —
            // the horizontal/vertical stripe artifact seen on mixed resolutions.
            const D2D1_SIZE_U texturePixels = texture->GetPixelSize();
            if (texturePixels.width == 0 || texturePixels.height == 0)
                return Error(error, L"SpriteRenderer texture has an empty pixel size.");
            textured->SetTransform(D2D1::Matrix3x2F::Scale(
                size.width / static_cast<float>(texturePixels.width),
                size.height / static_cast<float>(texturePixels.height)));
            textured->SetOpacity(static_cast<float>(spriteOpacity * nodeOpacity));
            if (cornerRadius > 0.0) {
                target->FillRoundedRectangle(
                    D2D1::RoundedRect(rect, static_cast<float>(cornerRadius), static_cast<float>(cornerRadius)),
                    textured.Get());
            } else {
                target->FillRectangle(rect, textured.Get());
            }
        } else {
            brush->SetColor(ToD2D(color, spriteOpacity * nodeOpacity));
            if (cornerRadius > 0.0) {
                target->FillRoundedRectangle(
                    D2D1::RoundedRect(rect, static_cast<float>(cornerRadius), static_cast<float>(cornerRadius)),
                    brush.Get());
            } else {
                target->FillRectangle(rect, brush.Get());
            }
        }

        target->SetTransform(hostTransform);
        if (drew) *drew = true;
        return true;
    }

    bool DrawAnalyticParticles(
        double timeSeconds,
        const D2D1_SIZE_F& size,
        const D2D1_MATRIX_3X2_F& hostTransform,
        bool* drew) {
        if (!target || !brush) return false;

        // Legacy LayeredSceneRenderer evaluates these fields against the *current
        // render target size* (not the source artwork's 1672x941 design box).
        // Preserve that behaviour here so ultrawide / portrait / scaled surfaces do
        // not relocate the particles during the scene-runtime migration.
        target->SetTransform(hostTransform);
        for (const auto& emitter : definition.particleEmitters) {
            if (!IsAnalyticEmitterMode(emitter.mode)) continue;
            const auto samples = EvaluateAnalyticParticleField(
                emitter,
                static_cast<double>(size.width),
                static_cast<double>(size.height),
                timeSeconds);
            for (const auto& sample : samples) {
                if (!std::isfinite(sample.x) || !std::isfinite(sample.y) ||
                    !std::isfinite(sample.radiusX) || !std::isfinite(sample.radiusY))
                    continue;
                const float rx = static_cast<float>(std::max(0.0, sample.radiusX));
                const float ry = static_cast<float>(std::max(0.0, sample.radiusY));
                if (rx <= 0.0f || ry <= 0.0f) continue;

                const float x = static_cast<float>(sample.x);
                const float y = static_cast<float>(sample.y);
                brush->SetColor(ToD2D(sample.color));
                target->FillEllipse(
                    D2D1::Ellipse(D2D1::Point2F(x, y), rx, ry),
                    brush.Get());

                // CometTrail marks only the head sample with cross=true. These two
                // one-pixel strokes reproduce LayeredSceneRenderer's visible moving
                // light head without copying any of the field formula into this backend.
                if (sample.cross) {
                    const float radius = std::max(rx, ry);
                    target->DrawLine(
                        D2D1::Point2F(x - radius * 3.0f, y),
                        D2D1::Point2F(x + radius * 3.0f, y),
                        brush.Get(), 1.0f);
                    target->DrawLine(
                        D2D1::Point2F(x, y - radius * 3.0f),
                        D2D1::Point2F(x, y + radius * 3.0f),
                        brush.Get(), 1.0f);
                }
                if (drew) *drew = true;
            }
        }
        return true;
    }

    bool Draw(float timeSeconds, const D2D1_SIZE_F& size, std::wstring* error) {
        if (!loaded || !target || !brush || !dwrite) return Error(error, L"Whale Scene D2D renderer is not loaded.");
        if (size.width <= 0.0f || size.height <= 0.0f) return Error(error, L"Whale Scene D2D render size is invalid.");
        if (!AdvanceClock(static_cast<double>(timeSeconds), error)) return false;

        ContentDataSnapshot data = WhaleTimeDataProvider::CaptureLocalTime();
        for (const auto& [path, value] : hostData) data.values[path] = value;

        D2D1_MATRIX_3X2_F hostTransform{};
        target->GetTransform(&hostTransform);

        D2D1_SIZE_F sceneCanvas = size;
        D2D1_MATRIX_3X2_F sceneHostTransform = hostTransform;
        if (definition.profile == RuntimeProfile::Wallpaper) {
            std::wstring canvasError;
            sceneCanvas = ResolveWallpaperCanvasSize(size, &canvasError);
            if (!canvasError.empty()) {
                target->SetTransform(hostTransform);
                return Error(error, canvasError);
            }
            // Each monitor owns its own render target and therefore its own cover
            // transform. A portrait monitor crops the same authored canvas around
            // the centre instead of stretching it or sampling outside the bitmap.
            sceneHostTransform = CoverCanvasTransform(sceneCanvas, size) * hostTransform;
        }

        bool drew = false;
        for (const auto& node : definition.scene.nodes) {
            if (!IsNodeEffectivelyEnabled(definition.scene, node)) continue;
            bool clipPushed = false;
            if (const auto* transform = FindTransform(node)) {
                const PropertyValue* live = runtime.GetProperty(PropertyAddress{transform->id, L"clipRect"});
                const Vec4* clipValue = live ? std::get_if<Vec4>(live) : nullptr;
                if (!clipValue) {
                    for (const auto& property : transform->properties) {
                        if (property.name == L"clipRect" && property.type == PropertyType::Vec4) {
                            clipValue = std::get_if<Vec4>(&property.defaultValue);
                            break;
                        }
                    }
                }
                if (clipValue) {
                    const NodeTransformState transformState = ReadTransformState(node, runtime);
                    ClipRectQuery query;
                    query.rect = ClipRectFromVec4(*clipValue);
                    query.position = transformState.position;
                    query.scale = transformState.scale;
                    query.canvasWidth = sceneCanvas.width;
                    query.canvasHeight = sceneCanvas.height;
                    ClipRectIntersection hit;
                    if (!ResolveClipRect(query, &hit)) continue;
                    target->SetTransform(sceneHostTransform);
                    target->PushAxisAlignedClip(
                        D2D1::RectF(static_cast<float>(hit.x),
                                    static_cast<float>(hit.y),
                                    static_cast<float>(hit.x + hit.width),
                                    static_cast<float>(hit.y + hit.height)),
                        D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                    clipPushed = true;
                }
            }
            bool nodeFailed = false;
            for (const auto& component : node.components) {
                if (component.kind == ComponentKind::TextRenderer) {
                    if (!DrawTextComponent(node, component, data, sceneCanvas, sceneHostTransform, &drew, error)) {
                        nodeFailed = true;
                        break;
                    }
                    continue;
                }
                if (component.kind != ComponentKind::SpriteRenderer) continue;
                if (!DrawSpriteComponent(node, component, sceneCanvas, sceneHostTransform, &drew, error)) {
                    nodeFailed = true;
                    break;
                }
            }
            if (clipPushed) target->PopAxisAlignedClip();
            if (nodeFailed) {
                target->SetTransform(hostTransform);
                return false;
            }
        }
        target->SetTransform(hostTransform);
        if (!DrawAnalyticParticles(
                static_cast<double>(timeSeconds), size, hostTransform, &drew)) {
            target->SetTransform(hostTransform);
            return Error(error, L"Cannot draw analytic particles in the D2D backend.");
        }
        target->SetTransform(hostTransform);

        if (!drew) return Error(error, L"Scene has no D2D-renderable component in the current MVP backend.");
        runtime.MarkPaintReady();
        lastRenderedGeneration = runtime.State().generation;
        lastError.clear();
        if (error) error->clear();
        return true;
    }

    bool SetParameter(std::wstring_view id, PropertyValue value, std::wstring* error) {
        if (!loaded) return Error(error, L"Whale Scene D2D renderer is not loaded.");
        std::wstring runtimeError;
        if (!runtime.SetParameter(id, std::move(value), &runtimeError)) return Error(error, runtimeError);
        lastError.clear();
        if (error) error->clear();
        return true;
    }

    bool SetInput(std::wstring_view id, PropertyValue value, std::wstring* error) {
        if (!loaded) return Error(error, L"Whale Scene D2D renderer is not loaded.");
        std::wstring runtimeError;
        if (!runtime.SetInput(id, std::move(value), &runtimeError)) return Error(error, runtimeError);
        lastError.clear();
        if (error) error->clear();
        return true;
    }

    // Exposed so a host can drive the scene's InputBus through InputBusPublisher
    // instead of re-implementing the "only write declared channels" rule. Null until a
    // package is loaded; the renderer owns the lifetime.
    WhaleSceneRuntime* Runtime() noexcept { return loaded ? &runtime : nullptr; }

    bool SetDataValue(std::wstring_view path, PropertyValue value, std::wstring* error) {
        if (!loaded) return Error(error, L"Whale Scene D2D renderer is not loaded.");
        if (path.empty() || path.size() > 256) return Error(error, L"Content host data path is invalid.");
        std::wstring capabilityError;
        if (!WhaleContentCapabilityBroker::CanRead(contentDefinition, path, &capabilityError))
            return Error(error, capabilityError);
        hostData[std::wstring(path)] = std::move(value);
        lastError.clear();
        if (error) error->clear();
        return true;
    }

    void ClearDataValues() noexcept {
        hostData.clear();
    }

    bool PrepareFrame(
        double timeSeconds,
        WhaleSceneFrameDemand* demand,
        std::uint32_t animationFps,
        std::wstring* error) {
        if (!loaded) return Error(error, L"Whale Scene D2D renderer is not loaded.");
        std::wstring schedulerError;
        if (!WhaleSceneFrameScheduler::AdvanceAndEvaluate(
                runtime, timeSeconds, lastRenderedGeneration, demand, animationFps, &schedulerError))
            return Error(error, schedulerError);
        lastError.clear();
        if (error) error->clear();
        return true;
    }

    void Reset() noexcept {
        packageFonts.Reset();
        dwrite.Reset();
        brush.Reset();
        spriteTextures.clear();
        wallpaperCanvasSize = {};
        wallpaperCanvasResolved = false;
        runtime.Reset();
        assets.Clear();
        hostData.clear();
        definition = {};
        contentDefinition = {};
        package = {};
        target = nullptr;
        loaded = false;
        lastRenderedGeneration = 0;
        lastError.clear();
    }

    bool Error(std::wstring* error, std::wstring message) {
        lastError = std::move(message);
        if (error) *error = lastError;
        return false;
    }
};

WhaleSceneD2DRenderer::WhaleSceneD2DRenderer() : impl_(std::make_unique<Impl>()) {}
WhaleSceneD2DRenderer::~WhaleSceneD2DRenderer() = default;

bool WhaleSceneD2DRenderer::Load(const fs::path& packageRoot, ID2D1RenderTarget* target, std::wstring* error) {
    return impl_->Load(packageRoot, target, error);
}

bool WhaleSceneD2DRenderer::Draw(float timeSeconds, const D2D1_SIZE_F& size, std::wstring* error) {
    return impl_->Draw(timeSeconds, size, error);
}

bool WhaleSceneD2DRenderer::SetParameter(std::wstring_view id, PropertyValue value, std::wstring* error) {
    return impl_->SetParameter(id, std::move(value), error);
}

bool WhaleSceneD2DRenderer::SetInput(std::wstring_view id, PropertyValue value, std::wstring* error) {
    return impl_->SetInput(id, std::move(value), error);
}

WhaleSceneRuntime* WhaleSceneD2DRenderer::Runtime() noexcept {
    return impl_ ? impl_->Runtime() : nullptr;
}

bool WhaleSceneD2DRenderer::SetDataValue(std::wstring_view path, PropertyValue value, std::wstring* error) {
    return impl_->SetDataValue(path, std::move(value), error);
}

void WhaleSceneD2DRenderer::ClearDataValues() noexcept {
    impl_->ClearDataValues();
}

bool WhaleSceneD2DRenderer::PrepareFrame(
    double timeSeconds,
    WhaleSceneFrameDemand* demand,
    std::uint32_t animationFps,
    std::wstring* error) {
    return impl_->PrepareFrame(timeSeconds, demand, animationFps, error);
}

void WhaleSceneD2DRenderer::Reset() noexcept { impl_->Reset(); }
bool WhaleSceneD2DRenderer::Loaded() const noexcept { return impl_->loaded; }
RuntimeProfile WhaleSceneD2DRenderer::Profile() const noexcept {
    return impl_->loaded ? impl_->definition.profile : RuntimeProfile::Wallpaper;
}
std::uint64_t WhaleSceneD2DRenderer::RuntimeGeneration() const noexcept {
    return impl_->loaded ? impl_->runtime.State().generation : 0;
}

std::wstring WhaleSceneD2DRenderer::PackageId() const {
    if (!impl_->loaded) return {};
    std::wstring result;
    for (unsigned char ch : impl_->package.manifest.id) result.push_back(static_cast<wchar_t>(ch));
    return result;
}

std::wstring WhaleSceneD2DRenderer::LastErrorText() const { return impl_->lastError; }

bool WhaleSceneD2DRenderer::SelfTest() {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool shouldUninitialize = SUCCEEDED(com);
    if (FAILED(com) && com != RPC_E_CHANGED_MODE) return false;

    std::error_code ec;
    const fs::path root = fs::temp_directory_path() /
        (L"WhaleDesK-SceneD2D-SelfTest-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()) + L".mdwidget");
    fs::remove_all(root, ec);
    fs::create_directories(root, ec);
    if (ec) {
        if (shouldUninitialize) CoUninitialize();
        return false;
    }

    constexpr std::string_view manifest = R"json({
      "schema":1,"id":"com.goodloong.selftest-widget","name":"Self Test Widget","author":"WhaleDesK","version":"1.0.0",
      "kind":"widget","runtime":"scene","entry":"scene.json","parameters":"parameters.json","capabilities":["clock.read","weather.read"]
    })json";
    constexpr std::string_view scene = R"json({
      "schema":1,"id":"scene://selftest-widget","kind":"widget","profile":"widget","rootNodeId":"node://root",
      "nodes":[
        {"id":"node://root","name":"Root","parentId":"","enabled":true,"components":[]},
        {"id":"node://background","name":"Background","parentId":"node://root","enabled":true,"components":[
          {"id":"component://background/transform","kind":"transform","properties":[
            {"name":"position","type":"vec2","default":[0.0,0.0]},
            {"name":"scale","type":"vec2","default":[0.5,0.5]},
            {"name":"rotation","type":"float","default":0.0},
            {"name":"opacity","type":"float","default":1.0}
          ]},
          {"id":"component://background/sprite","kind":"spriteRenderer","properties":[
            {"name":"opacity","type":"float","default":1.0},
            {"name":"tint","type":"color","default":[1.0,1.0,1.0,1.0]},
            {"name":"cornerRadius","type":"float","default":12.0},
            {"name":"materialId","type":"string","default":"material://background"}
          ]}
        ]},
        {"id":"node://clock","name":"Clock","parentId":"node://root","enabled":true,"components":[
          {"id":"component://clock/transform","kind":"transform","properties":[
            {"name":"position","type":"vec2","default":[0.0,0.0]},
            {"name":"scale","type":"vec2","default":[1.0,1.0]},
            {"name":"rotation","type":"float","default":0.0},
            {"name":"opacity","type":"float","default":1.0}
          ]},
          {"id":"component://clock/text","kind":"textRenderer","properties":[
            {"name":"value","type":"string","default":"{{time.hhmm}} {{weather.condition}}"},
            {"name":"fontSize","type":"float","default":18.0},
            {"name":"color","type":"color","default":[1.0,1.0,1.0,1.0]},
            {"name":"opacity","type":"float","default":1.0},
            {"name":"align","type":"string","default":"center"},
            {"name":"verticalAlign","type":"string","default":"center"},
            {"name":"fontFamily","type":"string","default":"Segoe UI"},
            {"name":"fontWeight","type":"int","default":600}
          ]}
        ]}
      ],
      "assets":[],"shaders":[],
      "materials":[{"id":"material://background","model":"builtin","builtinName":"solidColor","properties":[
        {"name":"color","type":"color","default":[0.2,0.4,0.8,1.0]}
      ],"textures":[]}],
      "inputs":[
        {"id":"input://frame/time","type":"float","default":0.0},
        {"id":"input://event/pulse","type":"bool","default":false}
      ],
      "bindings":[{"id":"binding://opacity","sourceKind":"parameter","sourceId":"param://opacity",
        "target":{"componentId":"component://background/sprite","propertyName":"opacity"},"scale":1.0,"offset":0.0}],
      "animations":[
        {"id":"animation://move","target":{"componentId":"component://background/transform","propertyName":"position"},
         "enabled":true,"loop":"once","duration":0.5,"trigger":{"mode":"inputRisingEdge","inputId":"input://event/pulse"},
         "keyframes":[{"time":0.0,"value":[0.0,0.0],"easing":"easeOut"},{"time":0.5,"value":[12.0,0.0],"easing":"linear"}]},
        {"id":"animation://scale","target":{"componentId":"component://background/transform","propertyName":"scale"},
         "enabled":true,"loop":"once","duration":0.5,"trigger":{"mode":"inputRisingEdge","inputId":"input://event/pulse"},
         "keyframes":[{"time":0.0,"value":[0.5,0.5],"easing":"easeInOut"},{"time":0.5,"value":[0.75,0.75],"easing":"linear"}]},
        {"id":"animation://rotate","target":{"componentId":"component://background/transform","propertyName":"rotation"},
         "enabled":true,"loop":"once","duration":0.5,"trigger":{"mode":"inputRisingEdge","inputId":"input://event/pulse"},
         "keyframes":[{"time":0.0,"value":0.0,"easing":"easeInOut"},{"time":0.5,"value":20.0,"easing":"linear"}]},
        {"id":"animation://tint","target":{"componentId":"component://background/sprite","propertyName":"tint"},
         "enabled":true,"loop":"once","duration":0.5,"trigger":{"mode":"inputRisingEdge","inputId":"input://event/pulse"},
         "keyframes":[{"time":0.0,"value":[1.0,1.0,1.0,1.0],"easing":"linear"},{"time":0.5,"value":[1.0,0.55,0.55,1.0],"easing":"linear"}]}
      ]
    })json";
    constexpr std::string_view parameters = R"json({"schema":1,"parameters":[{"id":"param://opacity","type":"float","default":0.9}]})json";

    bool ok = WriteTextFile(root / L"manifest.json", manifest) &&
              WriteTextFile(root / L"scene.json", scene) &&
              WriteTextFile(root / L"parameters.json", parameters);

    ComPtr<ID2D1Factory> factory;
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICBitmap> bitmap;
    ComPtr<ID2D1RenderTarget> target;
    if (ok) ok = SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf()));
    if (ok) ok = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(wic.GetAddressOf())));
    if (ok) ok = SUCCEEDED(wic->CreateBitmap(64, 64, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, bitmap.GetAddressOf()));
    if (ok) ok = SUCCEEDED(factory->CreateWicBitmapRenderTarget(bitmap.Get(), D2D1::RenderTargetProperties(), target.GetAddressOf()));

    // Phases B and C build their own sub-packages, so each one needs the files
    // WhaleContentPackage::Load insists on: a manifest whose kind matches the scene,
    // the parameter file the manifest declares, and a directory extension matching
    // the kind (.mdwall for wallpaper). The first version of this test wrote only
    // scene.json into each sub-package and every phase failed at Load with
    // "Whale content package requires manifest.json" — a cost of one Windows round trip
    // for something ContentPackage::Load decides in fifty lines of pure logic.
    const auto writeWallpaperPackage = [&](const fs::path& package, std::string_view sceneJson) {
        constexpr std::string_view wallpaperManifest = R"json({
          "schema":1,"id":"com.goodloong.selftest-textured","name":"Self Test Textured","author":"WhaleDesK","version":"1.0.0",
          "kind":"wallpaper","runtime":"scene","entry":"scene.json","parameters":"parameters.json","capabilities":[]
        })json";
        constexpr std::string_view emptyParameters = R"json({"schema":1,"parameters":[]})json";
        std::error_code local;
        fs::create_directories(package / L"assets", local);
        return WriteTextFile(package / L"manifest.json", wallpaperManifest) &&
               WriteTextFile(package / L"parameters.json", emptyParameters) &&
               WriteTextFile(package / L"scene.json", sceneJson);
    };

    std::wstring error;
    // A boolean with no output is unactionable in CI: this gate runs as a Windows step
    // whose only signal is the ::error:: annotations the wrapper emits, and
    // "SelfTest returned false" names nothing — it does not say which of the two phases
    // failed, or why. Every step below prints its own line, so the annotation carries
    // the failing step's name plus the renderer's error text.
    std::printf("\n--- WhaleSceneD2DRenderer::SelfTest ---\n");
    int failures = 0;
    auto Step = [&](bool condition, const char* what) {
        std::printf("  [%s] %s\n", condition ? "PASS" : "FAIL", what);
        if (!condition) {
            ++failures;
            ok = false;  // every step is guarded by `ok &&`, so this stops the cascade
            if (!error.empty()) std::printf("         (error = %ls)\n", error.c_str());
        }
        return condition;
    };

    WhaleSceneD2DRenderer renderer;
    Step(ok && renderer.Load(root, target.Get(), &error), "A. 加载纯色 + 文本的 widget 场景");
    Step(ok && renderer.SetParameter(L"param://opacity", 0.6, &error), "A. 参数透传(param://opacity)");
    Step(ok && renderer.SetDataValue(L"weather.condition", std::wstring(L"晴"), &error), "A. 宿主数据注入(weather.condition)");
    Step(ok && [&] {
        target->BeginDraw();
        target->Clear(D2D1::ColorF(D2D1::ColorF::Black));
        const bool drew = renderer.Draw(1.0f, D2D1::SizeF(64.0f, 64.0f), &error);
        return SUCCEEDED(target->EndDraw()) && drew && renderer.Loaded() &&
               renderer.Profile() == RuntimeProfile::Widget;
    }(), "A. 首帧绘制并 EndDraw,Loaded 与 profile 正确");
    Step(ok && [&] {
        WhaleSceneFrameDemand idleDemand;
        return renderer.PrepareFrame(1.0, &idleDemand, 60, &error) && !idleDemand.render;
    }(), "A. 静止时帧调度器不要求重绘");
    Step(ok && [&] {
        if (!renderer.SetInput(L"input://event/pulse", true, &error)) return false;
        WhaleSceneFrameDemand activeDemand;
        return renderer.PrepareFrame(1.0, &activeDemand, 60, &error) && activeDemand.render &&
               activeDemand.continuousAnimation && activeDemand.intervalMs == 17;
    }(), "A. 脉冲触发后进入连续动画(17ms 间隔)");
    Step(ok && [&] {
        target->BeginDraw();
        target->Clear(D2D1::ColorF(D2D1::ColorF::Black));
        const bool drew = renderer.Draw(1.25f, D2D1::SizeF(64.0f, 64.0f), &error);
        return SUCCEEDED(target->EndDraw()) && drew;
    }(), "A. 动画进行中再画一帧");
    Step(ok && [&] {
        WhaleSceneFrameDemand terminalDemand;
        if (!renderer.PrepareFrame(1.5, &terminalDemand, 60, &error) || !terminalDemand.render) return false;
        target->BeginDraw();
        target->Clear(D2D1::ColorF(D2D1::ColorF::Black));
        const bool drew = renderer.Draw(1.5f, D2D1::SizeF(64.0f, 64.0f), &error);
        return SUCCEEDED(target->EndDraw()) && drew;
    }(), "A. 动画收尾帧");
    Step(ok && [&] {
        WhaleSceneFrameDemand completedDemand;
        return renderer.PrepareFrame(1.75, &completedDemand, 60, &error) && !completedDemand.render;
    }(), "A. 动画结束后回到静止");

    ok = failures == 0;

    // --- Phase A-geometry: the solid sprite's own pixels, with nothing else on top. ---
    //
    // These pixel assertions used to live in phase A, and phase A is where they cannot
    // pass: that scene also has a centred white TextRenderer, and "HH:MM 晴" at 18px in a
    // 64px box is wider than the box, so it word-wraps to two lines. Its first line lands
    // at x≈[9.7,54.3], y≈[10.4,32] — which contains the (17,17) probe the assertion
    // expected to be a dark rounded corner. The sprite was drawn correctly the whole
    // time; the assertion was reading the clock's ink.
    //
    // A corner probe can only speak for the sprite when the sprite is alone. So this
    // phase draws the same kind of sprite in a package with no TextRenderer, and the
    // geometry assertions live here. Phase A keeps the structural checks (load, binding,
    // host data, first frame, frame demand, animation lifecycle) where they always were.
    if (ok) {
        constexpr std::string_view solidSpriteScene = R"json({
          "schema":1,"id":"scene://selftest-solid-sprite","kind":"wallpaper","profile":"wallpaper","rootNodeId":"node://root",
          "nodes":[
            {"id":"node://root","name":"Root","parentId":"","enabled":true,"components":[
              {"id":"component://root/transform","kind":"transform","properties":[
                {"name":"position","type":"vec2","default":[0.0,0.0]},
                {"name":"scale","type":"vec2","default":[1.0,1.0]},
                {"name":"rotation","type":"float","default":0.0},
                {"name":"opacity","type":"float","default":1.0}]}]},
            {"id":"node://panel","name":"Panel","parentId":"node://root","enabled":true,"components":[
              {"id":"component://panel/transform","kind":"transform","properties":[
                {"name":"position","type":"vec2","default":[0.0,0.0]},
                {"name":"scale","type":"vec2","default":[0.5,0.5]},
                {"name":"rotation","type":"float","default":0.0},
                {"name":"opacity","type":"float","default":1.0}]},
              {"id":"component://panel/sprite","kind":"spriteRenderer","properties":[
                {"name":"opacity","type":"float","default":1.0},
                {"name":"tint","type":"color","default":[1.0,1.0,1.0,1.0]},
                {"name":"cornerRadius","type":"float","default":12.0},
                {"name":"materialId","type":"string","default":"material://panel"}]}
            ]}
          ],
          "assets":[],"shaders":[],
          "materials":[{"id":"material://panel","model":"builtin","builtinName":"solidColor","properties":[
            {"name":"color","type":"color","default":[0.2,0.4,0.8,1.0]}
          ],"textures":[]}],
          "inputs":[{"id":"input://frame/time","type":"float","default":0.0}],
          "bindings":[],"animations":[]
        })json";
        const fs::path solid = root / L"solid.mdwall";
        WhaleSceneD2DRenderer solidRenderer;
        std::wstring solidError;
        if (ok && writeWallpaperPackage(solid, solidSpriteScene)) {
            Step(solidRenderer.Load(solid, target.Get(), &solidError),
                 "A2. 只有纯色 sprite 的场景加载(没有任何文本覆盖)");
            if (ok) {
                target->BeginDraw();
                target->Clear(D2D1::ColorF(D2D1::ColorF::Black));
                const bool drew = solidRenderer.Draw(1.0f, D2D1::SizeF(64.0f, 64.0f), &solidError);
                Step(SUCCEEDED(target->EndDraw()) && drew, "A2. 首帧绘制并 EndDraw");
            }
            // The DIAG prefix is load-bearing: the CI step surfaces this test's output
            // through a Select-String filter, and a diagnostic line that matches none of
            // its patterns is silently dropped. First version of this dump printed plain
            // lines, ran, failed, and told us nothing new — the round trip was wasted on
            // output nobody could read.
            auto dump = [&](UINT x, UINT y, const char* what) {
                const double coverage = PixelCoverage(bitmap.Get(), x, y);
                std::printf("         DIAG %-16s (%2u,%2u) BGRA = %3u,%3u,%3u,%3u  覆盖率 = %.3f\n",
                            what, x, y,
                            PixelChannel(bitmap.Get(), x, y, 0), PixelChannel(bitmap.Get(), x, y, 1),
                            PixelChannel(bitmap.Get(), x, y, 2), PixelChannel(bitmap.Get(), x, y, 3),
                            coverage);
            };
            // Dumped unconditionally, not only on failure: a passing assertion that prints
            // its numbers is what makes the next failing one diagnosable.
            // Thresholds are fractions of the sprite, so antialiasing cannot flip a
            // verdict: a point fully inside reads ~1.0, a point well outside reads 0.0,
            // and a point on the antialiased edge reads something in between — which is
            // why the "dark" probe below is deliberately 2.5px outside the arc rather
            // than the 1.07px that used to be sampled there.
            const double centreCoverage = PixelCoverage(bitmap.Get(), 32, 32);
            const double innerCornerCoverage = PixelCoverage(bitmap.Get(), 16, 16);
            const double outerCornerCoverage = PixelCoverage(bitmap.Get(), 2, 2);
            dump(32, 32, "centre");
            dump(16, 16, "inner corner");
            dump(2, 2, "outer corner");
            const bool centreColoured = centreCoverage > 0.5;
            const bool innerCornerClear = innerCornerCoverage < 0.02;
            const bool outerCornerClear = outerCornerCoverage < 0.02;
            // An edge scan, not just a centre/corner triple: it distinguishes "sprite not
            // drawn" from "drawn at the wrong extent, or scaled, or unrounded".
            std::printf("         DIAG y=32 scan:");
            for (UINT x = 0; x < 64; ++x) {
                // Coverage-based, so the two edge pixels report "lit" rather than sitting
                // in the antialiasing no-man's-land between the old 0 and the old 1.
                const bool lit = PixelCoverage(bitmap.Get(), x, 32) > 0.25;
                std::printf("%d", lit ? 1 : 0);
                if (x % 8 == 7) std::printf(" ");
            }
            std::printf("\n         DIAG expect : 00000000 11111111 11111111 11111111 00000000\n");
            Step(centreColoured && innerCornerClear && outerCornerClear,
                 "A2. 纯色 sprite 落在中心、圆角让四角留黑");
        }
        fs::remove_all(solid, ec);
    }

    // --- Phase B: a textured sprite, in a package that has no material at all. ---
    //
    // This is the phase that did not exist before, and the reason it matters: the
    // renderer's only other verifier is this function, and nothing called this
    // function. A draw path that no test reaches is not a verified draw path.
    //
    // The scene deliberately declares no materials. A textured sprite does not need
    // one, and if the textured branch were still gated behind a solidColor material
    // lookup this phase would draw nothing and fail on the first pixel assertion.
    if (ok) {
        const fs::path textured = root / L"textured.mdwall";
        fs::create_directories(textured / L"assets", ec);
        // Flat magenta, chosen because neither the phase-A blue nor the black clear
        // colour is anywhere near it, so a pass cannot come from the wrong source.
        constexpr UINT8 kMagentaBgra[4] = {0xB0, 0x00, 0xB0, 0xFF};
        constexpr std::string_view texturedScene = R"json({
          "schema":1,"id":"scene://selftest-textured","kind":"wallpaper","profile":"wallpaper","rootNodeId":"node://root",
          "nodes":[
            {"id":"node://root","name":"Root","parentId":"","enabled":true,"components":[]},
            {"id":"node://panel","name":"Panel","parentId":"node://root","enabled":true,"components":[
              {"id":"component://panel/transform","kind":"transform","properties":[
                {"name":"position","type":"vec2","default":[0.0,0.0]},
                {"name":"scale","type":"vec2","default":[1.0,1.0]},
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

        // The same manifest works: the manifest describes the package, and both phases
        // are scene-runtime content.
        ok = WriteSelfTestPng(wic.Get(), textured / L"assets" / L"panel.png", kMagentaBgra) &&
             writeWallpaperPackage(textured, texturedScene);
        Step(ok, "B. 用 WIC 写出 2x2 品红 PNG 并落成包内资产");

        WhaleSceneD2DRenderer texturedRenderer;
        Step(ok && texturedRenderer.Load(textured, target.Get(), &error),
             "B. 贴图场景加载(该场景一个 material 都没有)");
        Step(ok && [&] {
            target->BeginDraw();
            target->Clear(D2D1::ColorF(D2D1::ColorF::Black));
            const bool drew = texturedRenderer.Draw(1.0f, D2D1::SizeF(64.0f, 64.0f), &error);
            return SUCCEEDED(target->EndDraw()) && drew;
        }(), "B. 贴图 sprite 首帧绘制");
        Step(ok && (PixelChannel(bitmap.Get(), 32, 32, 0) == kMagentaBgra[0] &&
                    PixelChannel(bitmap.Get(), 32, 32, 1) == kMagentaBgra[1] &&
                    PixelChannel(bitmap.Get(), 32, 32, 2) == kMagentaBgra[2]),
             "B. 中心像素是 PNG 的品红(不是黑底,也不是 A 阶段的蓝)");
        Step(ok && PixelCoverage(bitmap.Get(), 1, 1) > 0.5,
             "B. 四角也有颜色(cornerRadius=0,即整块被 brush 覆盖)");
        Step(ok && [&] {
            // A second draw must reuse the decoded bitmap, not re-decode per frame, and
            // must produce the same pixels.
            target->BeginDraw();
            target->Clear(D2D1::ColorF(D2D1::ColorF::Black));
            const bool drew = texturedRenderer.Draw(2.0f, D2D1::SizeF(64.0f, 64.0f), &error);
            return SUCCEEDED(target->EndDraw()) && drew &&
                   PixelChannel(bitmap.Get(), 32, 32, 0) == kMagentaBgra[0];
        }(), "B. 连画第二遍结果一致(位图缓存生效,不是每帧重解码)");

        // B2 reproduces the mixed-resolution regression directly. A 2x2 background
        // contains four different quadrants; rendering it to 64x64 must preserve all
        // four. Without a bitmap-brush scale transform, CLAMP repeats the last source
        // row/column and almost the entire target becomes the bottom-right white pixel.
        if (ok) {
            constexpr std::string_view scalingScene = R"json({
              "schema":1,"id":"scene://selftest-wallpaper-scaling","kind":"wallpaper","profile":"wallpaper","rootNodeId":"node://root",
              "nodes":[
                {"id":"node://root","name":"Root","parentId":"","enabled":true,"components":[]},
                {"id":"node://layer/background","name":"background","parentId":"node://root","enabled":true,"components":[
                  {"id":"component://background/transform","kind":"transform","properties":[
                    {"name":"position","type":"vec2","default":[0.0,0.0]},
                    {"name":"scale","type":"vec2","default":[1.0,1.0]},
                    {"name":"rotation","type":"float","default":0.0},
                    {"name":"opacity","type":"float","default":1.0}]},
                  {"id":"component://background/sprite","kind":"spriteRenderer","properties":[
                    {"name":"opacity","type":"float","default":1.0},
                    {"name":"tint","type":"color","default":[1.0,1.0,1.0,1.0]},
                    {"name":"cornerRadius","type":"float","default":0.0},
                    {"name":"texture","type":"assetReference","default":"asset://layer/background/image"}]}
                ]}
              ],
              "assets":[{"id":"asset://layer/background/image","type":"image","source":"assets/background.png"}],
              "shaders":[],"materials":[],
              "inputs":[{"id":"input://frame/time","type":"float","default":0.0}],
              "bindings":[],"animations":[]
            })json";
            const fs::path scaling = root / L"scaling.mdwall";
            fs::create_directories(scaling / L"assets", ec);
            WhaleSceneD2DRenderer scalingRenderer;
            std::wstring scalingError;
            Step(WriteSelfTestQuadrantPng(wic.Get(), scaling / L"assets" / L"background.png") &&
                 writeWallpaperPackage(scaling, scalingScene) &&
                 scalingRenderer.Load(scaling, target.Get(), &scalingError),
                 "B2. 2x2 四象限背景作为 wallpaper 设计画布加载");
            if (ok) {
                target->BeginDraw();
                target->Clear(D2D1::ColorF(D2D1::ColorF::Black));
                const bool drew = scalingRenderer.Draw(1.0f, D2D1::SizeF(64.0f, 64.0f), &scalingError);
                const HRESULT ended = target->EndDraw();
                const auto dominant = [&](UINT x, UINT y, UINT channel) {
                    const UINT32 primary = PixelChannel(bitmap.Get(), x, y, channel);
                    const UINT32 a = PixelChannel(bitmap.Get(), x, y, (channel + 1) % 3);
                    const UINT32 b = PixelChannel(bitmap.Get(), x, y, (channel + 2) % 3);
                    return primary > 150 && primary > a + 70 && primary > b + 70;
                };
                const bool topLeftRed = dominant(4, 4, 2);
                const bool topRightGreen = dominant(59, 4, 1);
                const bool bottomLeftBlue = dominant(4, 59, 0);
                const bool bottomRightWhite =
                    PixelChannel(bitmap.Get(), 59, 59, 0) > 160 &&
                    PixelChannel(bitmap.Get(), 59, 59, 1) > 160 &&
                    PixelChannel(bitmap.Get(), 59, 59, 2) > 160;
                Step(SUCCEEDED(ended) && drew && topLeftRed && topRightGreen &&
                         bottomLeftBlue && bottomRightWhite,
                     "B2. 背景完整缩放到目标,四边没有 CLAMP 条纹");
            }
            fs::remove_all(scaling, ec);
        }

        // A non-white tint on a textured sprite is refused, not silently dropped. This
        // pins that refusal: without it the constraint could be quietly removed and
        // the scene would start drawing the wrong colour with nothing failing.
        if (ok) {
            constexpr std::string_view tintedScene = R"json({
              "schema":1,"id":"scene://selftest-tinted","kind":"wallpaper","profile":"wallpaper","rootNodeId":"node://root",
              "nodes":[
                {"id":"node://root","name":"Root","parentId":"","enabled":true,"components":[]},
                {"id":"node://panel","name":"Panel","parentId":"node://root","enabled":true,"components":[
                  {"id":"component://panel/transform","kind":"transform","properties":[
                    {"name":"position","type":"vec2","default":[0.0,0.0]},
                    {"name":"scale","type":"vec2","default":[1.0,1.0]},
                    {"name":"rotation","type":"float","default":0.0},
                    {"name":"opacity","type":"float","default":1.0}]},
                  {"id":"component://panel/sprite","kind":"spriteRenderer","properties":[
                    {"name":"opacity","type":"float","default":1.0},
                    {"name":"tint","type":"color","default":[0.0,1.0,0.0,1.0]},
                    {"name":"cornerRadius","type":"float","default":0.0},
                    {"name":"texture","type":"assetReference","default":"asset://panel/texture"}]}
                ]}
              ],
              "assets":[{"id":"asset://panel/texture","type":"image","source":"assets/panel.png"}],
              "shaders":[],"materials":[],
              "inputs":[{"id":"input://frame/time","type":"float","default":0.0}],
              "bindings":[],"animations":[]
            })json";
            const fs::path tinted = root / L"tinted.mdwall";
            fs::create_directories(tinted / L"assets", ec);
            WhaleSceneD2DRenderer tintedRenderer;
            std::wstring tintedError;
            // Load must still succeed: a non-white tint is a perfectly legal scene, and
            // the model validator accepts it. It is the draw path that refuses, which
            // is what makes the next assertion meaningful.
            if (ok && WriteSelfTestPng(wic.Get(), tinted / L"assets" / L"panel.png", kMagentaBgra) &&
                       writeWallpaperPackage(tinted, tintedScene)) {
                // Load must still succeed: a non-white tint is a perfectly legal scene,
                // and the model validator accepts it. It is the draw path that refuses.
                Step(tintedRenderer.Load(tinted, target.Get(), &tintedError),
                     "B. 非白色 tint 的场景仍然能加载(它在模型层合法)");
                if (ok) {
                    target->BeginDraw();
                    target->Clear(D2D1::ColorF(D2D1::ColorF::Black));
                    const bool drew = tintedRenderer.Draw(1.0f, D2D1::SizeF(64.0f, 64.0f), &tintedError);
                    // EndDraw first, then read the bitmap. A WIC bitmap render target does
                    // not write through until EndDraw, so Clear(black) and the refused draw
                    // are still sitting in the batch. Reading the pixel before EndDraw reads
                    // the *previous* frame's contents — which here was phase B's magenta
                    // textured sprite, so the "nothing may have been painted" check compared
                    // against magenta and could never pass. The renderer was right; the
                    // assertion was reading a stale frame.
                    const HRESULT ended = target->EndDraw();
                    const bool namedComponent =
                        tintedError.find(L"component://panel/sprite") != std::wstring::npos;
                    const bool nothingPainted = PixelCoverage(bitmap.Get(), 32, 32) < 0.02;
                    if (tintedError.empty()) tintedError = L"(绘制路径没有给出任何报错)";
                    error = tintedError;  // Step prints `error`, so surface the refusal's reason
                    Step(SUCCEEDED(ended) && !drew && namedComponent && nothingPainted,
                         "B. 非白色 tint 作用于贴图被拒,且报错点名组件、没有画出任何东西");
                    if (!SUCCEEDED(ended) || drew || !namedComponent || !nothingPainted) {
                        std::printf("         DIAG drew=%d namedComponent=%d nothingPainted=%d "
                                    "pixelCoverage=%.3f\n",
                                    drew ? 1 : 0, namedComponent ? 1 : 0, nothingPainted ? 1 : 0,
                                    PixelCoverage(bitmap.Get(), 32, 32));
                    }
                    error.clear();
                }
            }
        }
        // --- Phase C: analytic particles are pixels, not just parsed declarations. ---
        //
        // The pure WhaleAnalyticParticleField self-test pins Sparkle / CometTrail /
        // PetalFall formula fidelity. This phase pins the missing execution link: a
        // Scene Runtime emitter must actually reach a Windows D2D target. CometTrail
        // is used because its head has both a filled ellipse and the legacy cross,
        // covering the renderer-specific geometry the pure field cannot test.
        if (ok) {
            constexpr std::string_view particleScene = R"json({
              "schema":1,"id":"scene://selftest-analytic-particle","kind":"wallpaper","profile":"wallpaper","rootNodeId":"node://root",
              "nodes":[{"id":"node://root","name":"Root","parentId":"","enabled":true,"components":[]}],
              "assets":[],"shaders":[],"materials":[],
              "inputs":[{"id":"input://frame/time","type":"float","default":0.0}],
              "bindings":[],"animations":[],
              "particleEmitters":[{
                "id":"particle://selftest/comet","enabled":true,"mode":"cometTrail",
                "analyticCount":1,"analyticColor":[1.0,0.84,0.98,1.0],
                "analyticSpeed":0.10,"analyticOpacity":1.0
              }]
            })json";
            const fs::path particles = root / L"particles.mdwall";
            WhaleSceneD2DRenderer particleSceneRenderer;
            std::wstring particleError;
            if (ok && writeWallpaperPackage(particles, particleScene)) {
                Step(particleSceneRenderer.Load(particles, target.Get(), &particleError),
                     "C. 只有解析粒子的 Scene Runtime 场景可以加载");
                if (ok) {
                    target->BeginDraw();
                    target->Clear(D2D1::ColorF(D2D1::ColorF::Black));
                    const bool drew = particleSceneRenderer.Draw(
                        0.0f, D2D1::SizeF(64.0f, 64.0f), &particleError);
                    const HRESULT ended = target->EndDraw();
                    error = particleError;
                    Step(SUCCEEDED(ended) && drew,
                         "C. 没有 Sprite/Text 时解析粒子本身也算一次有效绘制");

                    ParticleEmitterDefinition emitter;
                    emitter.id = L"particle://selftest/comet";
                    emitter.mode = ParticleEmitterMode::CometTrail;
                    emitter.analyticCount = 1;
                    emitter.analyticColor = Color4{1.0, 0.84, 0.98, 1.0};
                    emitter.analyticSpeed = 0.10;
                    emitter.analyticOpacity = 1.0;
                    const auto samples =
                        EvaluateAnalyticParticleField(emitter, 64.0, 64.0, 0.0);
                    Step(!samples.empty() && samples.front().cross,
                         "C. 共享解析场给 comet head 标记 cross");

                    if (ok && !samples.empty()) {
                        const auto& head = samples.front();
                        const int cx = std::clamp(
                            static_cast<int>(std::lround(head.x)), 0, 63);
                        const int cy = std::clamp(
                            static_cast<int>(std::lround(head.y)), 0, 63);

                        UINT32 centreRed = 0;
                        for (int y = std::max(0, cy - 2); y <= std::min(63, cy + 2); ++y)
                            for (int x = std::max(0, cx - 2); x <= std::min(63, cx + 2); ++x)
                                centreRed = std::max(
                                    centreRed,
                                    PixelChannel(bitmap.Get(), static_cast<UINT>(x),
                                                 static_cast<UINT>(y), 2));

                        // The cross extends to radius*3 while the ellipse ends at
                        // radius. Probe the horizontal band strictly outside the
                        // ellipse; a hit here can only come from the cross stroke.
                        const int crossStart = std::clamp(
                            static_cast<int>(std::ceil(head.x + head.radiusX * 1.5)), 0, 63);
                        const int crossEnd = std::clamp(
                            static_cast<int>(std::floor(head.x + head.radiusX * 2.7)), 0, 63);
                        UINT32 crossRed = 0;
                        for (int y = std::max(0, cy - 1); y <= std::min(63, cy + 1); ++y)
                            for (int x = crossStart; x <= crossEnd; ++x)
                                crossRed = std::max(
                                    crossRed,
                                    PixelChannel(bitmap.Get(), static_cast<UINT>(x),
                                                 static_cast<UINT>(y), 2));

                        std::printf(
                            "         DIAG analytic comet centre=(%d,%d) centreRed=%u crossRed=%u\n",
                            cx, cy, centreRed, crossRed);
                        Step(centreRed > 32, "C. comet head 的椭圆真实落到 D2D 像素");
                        Step(crossRed > 8, "C. comet head 的十字延伸到椭圆之外");
                    }
                    error.clear();
                }
            }
            fs::remove_all(particles, ec);
        }

        // --- Phase D: a 3D scene is legal content this backend cannot draw. ---
        //
        // The model validator accepts spatial:3d deliberately — that is what makes the
        // declaration layer useful. Light/fog declared *without* 3d is already refused by
        // WhaleSceneRuntimeModel::Validate; the reverse (a valid 3D scene reaching a
        // backend with no projection) was refused by nobody, so it drew flat and dropped
        // every light silently. This pins the refusal.
        if (ok) {
            constexpr std::string_view spatial3DScene = R"json({
              "schema":1,"id":"scene://selftest-spatial-3d","kind":"wallpaper","profile":"wallpaper",
              "spatial":"3d","rootNodeId":"node://root",
              "nodes":[
                {"id":"node://root","name":"Root","parentId":"","enabled":true,"components":[]},
                {"id":"node://panel","name":"Panel","parentId":"node://root","enabled":true,"components":[
                  {"id":"component://panel/transform","kind":"transform","properties":[
                    {"name":"position","type":"vec2","default":[0.0,0.0]},
                    {"name":"scale","type":"vec2","default":[1.0,1.0]},
                    {"name":"rotation","type":"float","default":0.0},
                    {"name":"opacity","type":"float","default":1.0}]},
                  {"id":"component://panel/sprite","kind":"spriteRenderer","properties":[
                    {"name":"opacity","type":"float","default":1.0},
                    {"name":"tint","type":"color","default":[1.0,1.0,1.0,1.0]},
                    {"name":"cornerRadius","type":"float","default":0.0}]}
                ]}
              ],
              "assets":[],"shaders":[],
              "lights":[{"id":"light://key","type":"point","nodeId":"node://root",
                         "color":[1.0,1.0,1.0,1.0],"intensity":1.0,"range":100.0}],
              "fog":[],"materials":[],
              "inputs":[{"id":"input://frame/time","type":"float","default":0.0}],
              "bindings":[],"animations":[]
            })json";
            const fs::path spatial3D = root / L"spatial3d.mdwall";
            fs::create_directories(spatial3D, ec);
            WhaleSceneD2DRenderer spatialRenderer;
            std::wstring spatialError;
            if (ok && writeWallpaperPackage(spatial3D, spatial3DScene)) {
                const bool loaded = spatialRenderer.Load(spatial3D, target.Get(), &spatialError);
                error = spatialError;  // Step prints `error`, so surface the refusal's reason
                Step(!loaded && spatialError.find(L"scene://selftest-spatial-3d") != std::wstring::npos,
                     "D. spatial:3d 的场景被拒,且报错点名场景 id(而不是静默按 2D 画)");
                error.clear();
            }
            fs::remove_all(spatial3D, ec);
        }

        fs::remove_all(root / L"textured.mdwall", ec);
        fs::remove_all(root / L"tinted.mdwall", ec);
        fs::remove_all(root / L"spatial3d.mdwall", ec);
    }

    renderer.Reset();
    target.Reset();
    bitmap.Reset();
    wic.Reset();
    factory.Reset();
    fs::remove_all(root, ec);
    if (shouldUninitialize) CoUninitialize();
    std::printf("--- SelfTest:%d failure(s) ---\n", failures);
    return failures == 0;
}

} // namespace whaledesk::content
