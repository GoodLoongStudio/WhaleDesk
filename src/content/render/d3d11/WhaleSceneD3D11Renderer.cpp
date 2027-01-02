#include "whaledesk/WhaleSceneD3D11Renderer.h"

#include "whaledesk/WhaleAnchorPolicy.h"
#include "whaledesk/WhaleClipGeometry.h"
#include "whaledesk/WhaleInputBus.h"
#include "whaledesk/WhaleLayerParallax.h"
#include "whaledesk/WhaleAssetDatabase.h"
#include "whaledesk/WhaleAnalyticParticleField.h"
#include "whaledesk/WhaleContentDataBinding.h"
#include "whaledesk/WhaleContentDefinitionLoader.h"
#include "whaledesk/WhaleContentPackage.h"
#include "whaledesk/WhaleD3D11ParticleRenderer.h"
#include "whaledesk/WhaleD3D11RenderTarget.h"
#include "whaledesk/WhaleD3D11TextureLoader.h"
#include "whaledesk/WhaleD3D11VideoTexture.h"
#include "whaledesk/WhaleDWritePackageFonts.h"
#include "whaledesk/WhaleFontAssetPolicy.h"
#include "whaledesk/WhaleGpuParameterBlock.h"
#include "whaledesk/WhaleParticleRuntime.h"
#include "whaledesk/WhaleParticleSerializer.h"
#include "whaledesk/WhalePostProcessCompiler.h"
#include "whaledesk/WhalePostProcessShaderLibrary.h"
#include "whaledesk/WhaleRenderGraph.h"
#include "whaledesk/WhaleSceneRuntime.h"
#include "whaledesk/WhaleSceneSerializer.h"
#include "whaledesk/WhaleSceneSpriteOrder.h"
#include "whaledesk/WhaleShaderContract.h"
#include "whaledesk/WhaleSpriteBlendMode.h"
#include "whaledesk/WhaleSpriteEffectPolicy.h"
#include "whaledesk/WhaleSpriteMaskPolicy.h"
#include "whaledesk/WhaleSpriteMaterialPolicy.h"
#include "whaledesk/WhaleScene3DMath.h"
#include "whaledesk/WhalePuppetMeshDeformer.h"
#include "whaledesk/WhaleHdrAndSafetyPolicy.h"
#include "whaledesk/WhaleUtf8.h"

#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <d2d1.h>
#include <d2d1helper.h>
#include <dwrite.h>
#include <dxgi.h>
#if defined(__has_include)
#if __has_include(<dxgi1_6.h>)
#include <dxgi1_6.h>
#define WHALEDESK_HAS_DXGI16 1
#endif
#endif
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;

namespace whaledesk::content {
namespace {

constexpr std::wstring_view kSceneColorResource = L"renderres://scene-color";
constexpr std::wstring_view kBackbufferResource = L"renderres://backbuffer";
constexpr std::size_t kPostProcessEffectCount = 13;
constexpr double kPi = 3.14159265358979323846;

bool Fail(std::wstring* error, std::wstring message) {
    if (error) *error = std::move(message);
    return false;
}

std::uint64_t ParticleGpuInstanceCapacity(const ParticleEmitterDefinition& emitter) noexcept {
    if (emitter.mode == ParticleEmitterMode::Simulated) return emitter.maxParticles;

    const AnalyticParticleLimits limits;
    if (emitter.mode == ParticleEmitterMode::Sparkle)
        return std::min(emitter.analyticCount, limits.maxSparkles);
    if (emitter.mode == ParticleEmitterMode::PetalFall)
        return std::min(emitter.analyticCount, limits.maxPetals);
    if (emitter.mode == ParticleEmitterMode::Rain)
        return std::min(emitter.analyticCount, limits.maxRain);
    if (emitter.mode == ParticleEmitterMode::Snow)
        return std::min(emitter.analyticCount, limits.maxSnow);
    if (emitter.mode == ParticleEmitterMode::CometTrail) {
        const std::uint64_t comets = std::min(emitter.analyticCount, limits.maxComets);
        // Each comet can produce maxTrailSteps ellipse samples. Its head can also
        // expand into two rectangle instances for the cross.
        return comets * static_cast<std::uint64_t>(limits.maxTrailSteps + 2u);
    }
    return 0;
}

std::string ReadTextFile(const fs::path& path, std::size_t maxBytes = 4 * 1024 * 1024) {
    std::ifstream input(path, std::ios::binary);
    if (!input) return {};
    input.seekg(0, std::ios::end);
    const auto length = input.tellg();
    if (length < 0 || static_cast<unsigned long long>(length) > maxBytes) return {};
    input.seekg(0, std::ios::beg);
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

std::wstring Utf8Diagnostic(const void* data, std::size_t size) {
    if (!data || size == 0) return {};
    const auto* bytes = static_cast<const char*>(data);
    const int needed = MultiByteToWideChar(CP_UTF8, 0, bytes, static_cast<int>(size), nullptr, 0);
    if (needed <= 0) return L"Shader compiler returned diagnostics.";
    std::wstring out(static_cast<std::size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, bytes, static_cast<int>(size), out.data(), needed);
    return out;
}

const SceneComponentDefinition* FindTransform(const SceneNodeDefinition& node) noexcept {
    for (const auto& component : node.components) {
        if (component.kind == ComponentKind::Transform) return &component;
    }
    return nullptr;
}

const PropertyDefinition* FindComponentProperty(
    const SceneComponentDefinition& component, std::wstring_view name) {
    for (const auto& property : component.properties) if (property.name == name) return &property;
    return nullptr;
}

const PropertyDefinition* FindMaterialProperty(
    const MaterialDefinition& material, std::wstring_view name) {
    for (const auto& property : material.properties) if (property.name == name) return &property;
    return nullptr;
}

const ShaderDefinition* FindShader(const SceneDefinition& scene, std::wstring_view id) {
    for (const auto& shader : scene.shaders) if (shader.id == id) return &shader;
    return nullptr;
}

std::wstring MaterialIdFor(
    const SceneComponentDefinition& component,
    const WhaleSceneRuntime& runtime) {
    if (const auto* current = runtime.GetProperty(PropertyAddress{component.id, L"materialId"})) {
        if (const auto* id = std::get_if<std::wstring>(current)) return *id;
    }
    if (const auto* property = FindComponentProperty(component, L"materialId")) {
        if (const auto* id = std::get_if<std::wstring>(&property->defaultValue)) return *id;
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

Vec3 ReadVec3(const PropertyValue* value, Vec3 fallback) {
    if (const auto* vector = value ? std::get_if<Vec3>(value) : nullptr) {
        if (std::isfinite(vector->x) && std::isfinite(vector->y) && std::isfinite(vector->z)) return *vector;
    }
    if (const auto* vec2 = value ? std::get_if<Vec2>(value) : nullptr) {
        if (std::isfinite(vec2->x) && std::isfinite(vec2->y)) return Vec3{vec2->x, vec2->y, fallback.z};
    }
    return fallback;
}

bool ReadBool(const PropertyValue* value, bool fallback) {
    const auto* flag = value ? std::get_if<bool>(value) : nullptr;
    return flag ? *flag : fallback;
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

DWRITE_TEXT_ALIGNMENT ToDWriteTextAlignment(SceneTextAlign align) noexcept {
    switch (align) {
    case SceneTextAlign::Center: return DWRITE_TEXT_ALIGNMENT_CENTER;
    case SceneTextAlign::Trailing: return DWRITE_TEXT_ALIGNMENT_TRAILING;
    case SceneTextAlign::Leading: break;
    }
    return DWRITE_TEXT_ALIGNMENT_LEADING;
}

DWRITE_PARAGRAPH_ALIGNMENT ToDWriteParagraphAlignment(SceneTextVerticalAlign align) noexcept {
    switch (align) {
    case SceneTextVerticalAlign::Center: return DWRITE_PARAGRAPH_ALIGNMENT_CENTER;
    case SceneTextVerticalAlign::Far: return DWRITE_PARAGRAPH_ALIGNMENT_FAR;
    case SceneTextVerticalAlign::Near: break;
    }
    return DWRITE_PARAGRAPH_ALIGNMENT_NEAR;
}

struct NodeTransformState {
    Vec2 position{};
    Vec2 scale{1.0, 1.0};
    double rotationDegrees{};
    double opacity{1.0};
    // WALL-01 锚点:旋转/缩放支点(节点盒内归一化)。缺省 (0.5,0.5) = 画布中心,
    // 即改动前的行为。hasAnchorPivot 只在显式 anchor 偏离默认时为真,让默认路径
    // 与改动前逐位一致(见 BuildLocalWorld 的双分支)。解析逻辑与 D2D 后端逐字一致。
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
    state.rotationDegrees = ReadFloat(runtime.GetProperty(PropertyAddress{transform->id, L"rotation"}), 0.0);
    state.opacity = ReadFloat(runtime.GetProperty(PropertyAddress{transform->id, L"opacity"}), 1.0);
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

void SetIdentity(float (&matrix)[16]) {
    std::fill(std::begin(matrix), std::end(matrix), 0.0f);
    matrix[0] = 1.0f;
    matrix[5] = 1.0f;
    matrix[10] = 1.0f;
    matrix[15] = 1.0f;
}

void MultiplyColumnMajor(
    const float (&left)[16],
    const float (&right)[16],
    float (&output)[16]) noexcept {
    float result[16]{};
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            float value = 0.0f;
            for (int k = 0; k < 4; ++k)
                value += left[k * 4 + row] * right[column * 4 + k];
            result[column * 4 + row] = value;
        }
    }
    std::copy(std::begin(result), std::end(result), std::begin(output));
}

void BuildLocalWorld(
    const NodeTransformState& transform,
    unsigned width,
    unsigned height,
    float (&matrix)[16]) noexcept {
    SetIdentity(matrix);
    const double radians = transform.rotationDegrees * kPi / 180.0;
    const float cosine = static_cast<float>(std::cos(radians));
    const float sine = static_cast<float>(std::sin(radians));
    const float sx = static_cast<float>(transform.scale.x);
    const float sy = static_cast<float>(transform.scale.y);
    matrix[0] = cosine * sx;
    matrix[1] = sine * sx;
    matrix[4] = -sine * sy;
    matrix[5] = cosine * sy;
    if (transform.hasAnchorPivot) {
        // WALL-01 锚点:缩放/旋转绕 size*anchor。场景四边形铺满裁切空间 [-1,1],
        // 画布中心即原点;像素支点 (anchor.x*w, anchor.y*h)(y 向下)对应裁切空间
        // (2*anchor.x-1, 1-2*anchor.y)。支点平移展开后平移列 = C + RS*(T - C);
        // C = 0 时退化为 T,所以默认路径走下面的原表达式,保证逐位一致。
        const float cx = static_cast<float>(2.0 * transform.anchor.x - 1.0);
        const float cy = static_cast<float>(1.0 - 2.0 * transform.anchor.y);
        const float tx = width == 0 ? 0.0f : static_cast<float>(2.0 * transform.position.x / static_cast<double>(width));
        const float ty = height == 0 ? 0.0f : static_cast<float>(-2.0 * transform.position.y / static_cast<double>(height));
        const float rx = tx - cx;
        const float ry = ty - cy;
        matrix[12] = cx + matrix[0] * rx + matrix[4] * ry;
        matrix[13] = cy + matrix[1] * rx + matrix[5] * ry;
    } else {
        matrix[12] = width == 0 ? 0.0f : static_cast<float>(2.0 * transform.position.x / static_cast<double>(width));
        matrix[13] = height == 0 ? 0.0f : static_cast<float>(-2.0 * transform.position.y / static_cast<double>(height));
    }
}

void BuildNodeWorld(
    const SceneDefinition& scene,
    const SceneNodeDefinition& node,
    const WhaleSceneRuntime& runtime,
    unsigned width,
    unsigned height,
    float (&world)[16]) noexcept {
    SetIdentity(world);
    const SceneNodeDefinition* current = &node;
    for (std::size_t depth = 0; current && depth <= scene.nodes.size(); ++depth) {
        float local[16]{};
        float composed[16]{};
        BuildLocalWorld(ReadTransformState(*current, runtime), width, height, local);
        MultiplyColumnMajor(local, world, composed);
        std::copy(std::begin(composed), std::end(composed), std::begin(world));
        if (current->parentId.empty()) break;
        current = WhaleSceneModel::FindNode(scene, current->parentId);
    }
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

D2D1_MATRIX_3X2_F LocalD2DTransformMatrix(
    const NodeTransformState& transform,
    const D2D1_SIZE_F& size) noexcept {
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

D2D1_MATRIX_3X2_F ResolveNodeD2DTransform(
    const SceneDefinition& scene,
    const SceneNodeDefinition& node,
    const WhaleSceneRuntime& runtime,
    const D2D1_SIZE_F& size) noexcept {
    D2D1_MATRIX_3X2_F matrix = D2D1::Matrix3x2F::Identity();
    const SceneNodeDefinition* current = &node;
    for (std::size_t depth = 0; current && depth <= scene.nodes.size(); ++depth) {
        matrix = matrix * LocalD2DTransformMatrix(ReadTransformState(*current, runtime), size);
        if (current->parentId.empty()) break;
        current = WhaleSceneModel::FindNode(scene, current->parentId);
    }
    return matrix;
}

bool TransformMathSelfTest() noexcept {
    NodeTransformState transform;
    transform.position = Vec2{10.0, 5.0};
    transform.scale = Vec2{0.5, 0.25};
    transform.rotationDegrees = 0.0;
    float matrix[16]{};
    BuildLocalWorld(transform, 100, 50, matrix);
    return std::abs(matrix[0] - 0.5f) < 0.0001f &&
           std::abs(matrix[5] - 0.25f) < 0.0001f &&
           std::abs(matrix[12] - 0.2f) < 0.0001f &&
           std::abs(matrix[13] + 0.2f) < 0.0001f &&
           matrix[10] == 1.0f && matrix[15] == 1.0f;
}

std::size_t PostProcessShaderIndex(PostProcessEffectKind effect) noexcept {
    return static_cast<std::size_t>(effect);
}

int TextureRegisterForSlot(std::wstring_view slot) {
    if (slot == L"input" || slot == L"inputTexture" || slot == L"t0") return 0;
    if (slot == L"mask" || slot == L"maskTexture" || slot == L"t1") return 1;
    if (slot.size() == 5 && slot.substr(0, 4) == L"user" && slot[4] >= L'0' && slot[4] <= L'7')
        return 8 + static_cast<int>(slot[4] - L'0');
    if (slot.size() >= 2 && slot[0] == L't') {
        unsigned value = 0;
        for (wchar_t ch : slot.substr(1)) {
            if (ch < L'0' || ch > L'9') return -1;
            value = value * 10u + static_cast<unsigned>(ch - L'0');
        }
        if (value == 0 || value == 1 || (value >= 8 && value <= 15)) return static_cast<int>(value);
    }
    return -1;
}

std::string EngineFullscreenVertexShader() {
    std::string source(WhaleShaderContract::HlslPreamble());
    source += R"HLSL(
struct WhaleVertexOutput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

WhaleVertexOutput WhaleBuiltinFullscreenVertex(uint vertexId : SV_VertexID)
{
    WhaleVertexOutput output;
    float2 position;
    if (vertexId == 0) position = float2(-1.0, -1.0);
    else if (vertexId == 1) position = float2(-1.0, 3.0);
    else position = float2(3.0, -1.0);
    output.position = float4(position, 0.0, 1.0);
    output.uv = float2((position.x + 1.0) * 0.5, 1.0 - (position.y + 1.0) * 0.5);
    return output;
}
)HLSL";
    return source;
}

std::string EngineSceneVertexShader() {
    std::string source(WhaleShaderContract::HlslPreamble());
    source += R"HLSL(
struct WhaleVertexOutput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

WhaleVertexOutput WhaleBuiltinSceneVertex(uint vertexId : SV_VertexID)
{
    WhaleVertexOutput output;
    float2 position;
    float2 uv;
    if (vertexId == 0) { position = float2(-1.0, -1.0); uv = float2(0.0, 1.0); }
    else if (vertexId == 1) { position = float2(-1.0, 1.0); uv = float2(0.0, 0.0); }
    else if (vertexId == 2) { position = float2(1.0, -1.0); uv = float2(1.0, 1.0); }
    else if (vertexId == 3) { position = float2(1.0, -1.0); uv = float2(1.0, 1.0); }
    else if (vertexId == 4) { position = float2(-1.0, 1.0); uv = float2(0.0, 0.0); }
    else { position = float2(1.0, 1.0); uv = float2(1.0, 0.0); }
    output.position = mul(WhaleWorld, float4(position, 0.0, 1.0));
    output.uv = uv;
    return output;
}
)HLSL";
    return source;
}

std::string EngineSolidPixelShader() {
    std::string source(WhaleShaderContract::HlslPreamble());
    source += R"HLSL(
struct WhaleVertexOutput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float4 WhaleBuiltinSolid(WhaleVertexOutput input) : SV_Target
{
    uint flags = (uint)(WhaleObjectReserved0 + 0.5);
    float alpha = WhaleObjectColor.a * WhaleObjectOpacity;
    if ((flags & 2u) != 0u)
    {
        float4 maskSample = WhaleMaskTexture.Sample(WhaleLinearSampler, input.uv);
        uint ch = (flags >> 2u) & 3u;
        float maskFactor = 1.0;
        if (ch == 0u) maskFactor = dot(maskSample.rgb, float3(0.2126, 0.7152, 0.0722)) * maskSample.a;
        else if (ch == 1u) maskFactor = maskSample.a;
        else if (ch == 2u) maskFactor = maskSample.r;
        else maskFactor = 1.0 - dot(maskSample.rgb, float3(0.2126, 0.7152, 0.0722)) * maskSample.a;
        alpha *= saturate(maskFactor);
    }
    float rgbScale = (flags & 1u) != 0u ? alpha : 1.0;
    return float4(WhaleObjectColor.rgb * rgbScale, alpha);
}
)HLSL";
    return source;
}

// The sprite's own `texture` asset, sampled at t0. Tint is free on this path: it is a
// shader constant (WhaleObjectColor) and this shader is one instruction, so there is no
// reason to refuse a non-white tint the way the D2D backend has to — `ID2D1BitmapBrush`
// has no colour member and `ID2D1RenderTarget` has no effect API.
//
// `WhaleObjectReserved0` carries integer flags packed by PackSpriteObjectFlags:
//   bit 0: premultiply RGB by alpha (Multiply/Screen)
//   bit 1: sample WhaleMaskTexture (t1) to modulate alpha
//   bits 2..3: mask channel (0=luma, 1=alpha, 2=red, 3=invertLuma)
std::string EngineTexturedPixelShader() {
    std::string source(WhaleShaderContract::HlslPreamble());
    source += R"HLSL(
struct WhaleVertexOutput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float4 WhaleBuiltinTextured(WhaleVertexOutput input) : SV_Target
{
    uint flags = (uint)(WhaleObjectReserved0 + 0.5);
    float4 albedo = WhaleInputTexture.Sample(WhaleLinearSampler, input.uv);
    float alpha = albedo.a * WhaleObjectColor.a * WhaleObjectOpacity;
    if ((flags & 2u) != 0u)
    {
        float4 maskSample = WhaleMaskTexture.Sample(WhaleLinearSampler, input.uv);
        uint ch = (flags >> 2u) & 3u;
        float maskFactor = 1.0;
        if (ch == 0u) maskFactor = dot(maskSample.rgb, float3(0.2126, 0.7152, 0.0722)) * maskSample.a;
        else if (ch == 1u) maskFactor = maskSample.a;
        else if (ch == 2u) maskFactor = maskSample.r;
        else maskFactor = 1.0 - dot(maskSample.rgb, float3(0.2126, 0.7152, 0.0722)) * maskSample.a;
        alpha *= saturate(maskFactor);
    }
    float rgbScale = (flags & 1u) != 0u ? alpha : 1.0;
    return float4(albedo.rgb * WhaleObjectColor.rgb * rgbScale, alpha);
}
)HLSL";
    return source;
}

// WE-B3 / WE-B4: Engine-provided 2.5D sprite effects (depthParallax, waterFlow,
// ripple, foliageSway). Uses private cbuffer b4 so WhaleShaderContract ABI v1
// (b0..b3) stays untouched.
std::string EngineEffectPixelShader() {
    std::string source(WhaleShaderContract::HlslPreamble());
    source += R"HLSL(
cbuffer WhaleSpriteEffect : register(b4)
{
    uint WhaleEffectKind;
    float WhaleEffectStrength;
    float WhaleEffectSpeed;
    float WhaleEffectFrequency;
    float WhaleEffectParam0;
    float WhaleEffectParam1;
    float WhaleEffectFocus;
    float WhaleEffectHasMask;
};

struct WhaleVertexOutput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float WhaleReadEffectMask(float2 uv, uint ch)
{
    float4 s = WhaleMaskTexture.Sample(WhaleLinearSampler, uv);
    if (ch == 0u) return saturate(dot(s.rgb, float3(0.2126, 0.7152, 0.0722)) * s.a);
    if (ch == 1u) return saturate(s.a);
    if (ch == 2u) return saturate(s.r);
    return saturate(1.0 - dot(s.rgb, float3(0.2126, 0.7152, 0.0722)) * s.a);
}

float4 WhaleBuiltinEffect(WhaleVertexOutput input) : SV_Target
{
    uint flags = (uint)(WhaleObjectReserved0 + 0.5);
    uint ch = (flags >> 2u) & 3u;
    float maskWeight = WhaleEffectHasMask > 0.5 ? WhaleReadEffectMask(input.uv, ch) : 1.0;
    float4 albedo = float4(0.0, 0.0, 0.0, 1.0);

    if (WhaleEffectKind == 1u)
    {
        // depthParallax: t1 is a depth map (0=far, 1=near). Two-step refinement keeps
        // foreground edges crisp while shifting along pointer direction (Param0, Param1).
        float2 dir = float2(WhaleEffectParam0, WhaleEffectParam1);
        float d0 = WhaleReadEffectMask(input.uv, ch);
        float2 uv1 = saturate(input.uv - dir * ((d0 - WhaleEffectFocus) * WhaleEffectStrength));
        float d1 = WhaleReadEffectMask(uv1, ch);
        float dAvg = 0.5 * (d0 + d1);
        float2 sampleUv = saturate(input.uv - dir * ((dAvg - WhaleEffectFocus) * WhaleEffectStrength));
        albedo = WhaleInputTexture.Sample(WhaleLinearSampler, sampleUv);
    }
    else if (WhaleEffectKind == 2u)
    {
        // waterFlow: dual-phase cross-faded UV flow modulated by optional mask.
        float2 flowDir = float2(WhaleEffectParam0, WhaleEffectParam1);
        float dirLen = length(flowDir);
        flowDir = dirLen > 1e-4 ? (flowDir / dirLen) : float2(1.0, 0.0);
        float phase0 = frac(WhaleTime * WhaleEffectSpeed);
        float phase1 = frac(WhaleTime * WhaleEffectSpeed + 0.5);
        float blend = abs(2.0 * phase0 - 1.0);
        float wave = sin(dot(input.uv, flowDir.yx) * WhaleEffectFrequency + WhaleTime * WhaleEffectSpeed * 6.2831853) * 0.15;
        float2 perp = float2(-flowDir.y, flowDir.x);
        float2 disp0 = (flowDir * (phase0 - 0.5) + perp * wave) * WhaleEffectStrength * maskWeight;
        float2 disp1 = (flowDir * (phase1 - 0.5) - perp * wave) * WhaleEffectStrength * maskWeight;
        float4 c0 = WhaleInputTexture.Sample(WhaleLinearSampler, saturate(input.uv - disp0));
        float4 c1 = WhaleInputTexture.Sample(WhaleLinearSampler, saturate(input.uv - disp1));
        albedo = lerp(c0, c1, blend);
    }
    else if (WhaleEffectKind == 3u)
    {
        // ripple: animated radial wave around (Param0, Param1), weighted by optional mask.
        float2 delta = input.uv - float2(WhaleEffectParam0, WhaleEffectParam1);
        float dist = length(delta);
        float2 radial = dist > 1e-4 ? (delta / dist) : float2(0.0, 0.0);
        float wave = sin(dist * WhaleEffectFrequency - WhaleTime * WhaleEffectSpeed * 6.2831853);
        float falloff = exp(-dist * 2.0);
        float2 sampleUv = saturate(input.uv + radial * (wave * falloff * WhaleEffectStrength * maskWeight));
        albedo = WhaleInputTexture.Sample(WhaleLinearSampler, sampleUv);
    }
    else if (WhaleEffectKind == 4u)
    {
        // foliageSway: multi-harmonic wind sway weighted by mask (black=anchored root).
        float t = WhaleTime * WhaleEffectSpeed;
        float swayX = sin(t * 2.3 + input.uv.y * WhaleEffectFrequency + input.uv.x * 2.0) * 0.7
                    + sin(t * 4.1 + input.uv.y * WhaleEffectFrequency * 1.9) * 0.3;
        float swayY = cos(t * 1.9 + input.uv.x * WhaleEffectFrequency) * 0.35;
        float2 sampleUv = saturate(input.uv + float2(swayX, swayY) * (WhaleEffectStrength * maskWeight));
        albedo = WhaleInputTexture.Sample(WhaleLinearSampler, sampleUv);
    }
    else
    {
        albedo = WhaleInputTexture.Sample(WhaleLinearSampler, input.uv);
    }

    float alpha = albedo.a * WhaleObjectColor.a * WhaleObjectOpacity;
    float rgbScale = (flags & 1u) != 0u ? alpha : 1.0;
    return float4(albedo.rgb * WhaleObjectColor.rgb * rgbScale, alpha);
}
)HLSL";
    return source;
}

std::string EngineCopyPixelShader() {
    std::string source(WhaleShaderContract::HlslPreamble());
    source += R"HLSL(
struct WhaleVertexOutput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float4 WhaleBuiltinCopy(WhaleVertexOutput input) : SV_Target
{
    return WhaleInputTexture.Sample(WhaleLinearSampler, input.uv);
}
)HLSL";
    return source;
}

// WE-D2: Dynamic deformed 2D puppet vertex shader that transforms deformed quad
// vertices through WhaleWorld while preserving source UVs.
std::string EnginePuppetVertexShader() {
    std::string source(WhaleShaderContract::HlslPreamble());
    source += R"HLSL(
struct PuppetVertexInput
{
    float2 pos : POSITION;
    float2 uv : TEXCOORD0;
};

struct WhaleVertexOutput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

WhaleVertexOutput WhaleBuiltinPuppetVertex(PuppetVertexInput input)
{
    WhaleVertexOutput output;
    output.position = mul(WhaleWorld, float4(input.pos, 0.0, 1.0));
    output.uv = input.uv;
    return output;
}
)HLSL";
    return source;
}

// WE-D1: 3D mesh vertex & Blinn-Phong + 12-light + Linear/Exponential fog pixel shaders.
std::string EngineScene3DVertexShader() {
    return R"HLSL(
struct GpuLight3D
{
    float4 posAndType;
    float4 dirAndRange;
    float4 colorAndIntensity;
    float4 spotParams;
};

cbuffer WhaleScene3D : register(b0)
{
    row_major float4x4 WhaleViewProj;
    float4 WhaleCameraPosAndAmbient;
    float4 WhaleFogColorAndEnabled;
    float4 WhaleFogParams;
    GpuLight3D WhaleLights[12];
};

cbuffer WhaleMeshObject3D : register(b1)
{
    row_major float4x4 WhaleMeshWorld;
    float4 WhaleMeshBaseColor;
    float4 WhaleMeshMaterialParams;
};

cbuffer WhaleMeshSkin3D : register(b2)
{
    row_major float4x4 WhaleSkinBones[256];
    uint4 WhaleSkinParams;
};

struct Mesh3DVertexInput
{
    float3 pos : POSITION;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD0;
    uint4 joints : BLENDINDICES0;
    float4 weights : BLENDWEIGHT0;
};

struct Mesh3DVertexOutput
{
    float4 position : SV_Position;
    float3 worldPos : TEXCOORD0;
    float3 worldNormal : TEXCOORD1;
    float2 uv : TEXCOORD2;
};

Mesh3DVertexOutput WhaleScene3DVertex(Mesh3DVertexInput input)
{
    Mesh3DVertexOutput output;
    float3 skinnedPos = input.pos;
    float3 skinnedNormal = input.normal;
    if (WhaleSkinParams.x != 0u && WhaleSkinParams.y > 0u)
    {
        uint maxBone = min(WhaleSkinParams.y, 256u) - 1u;
        uint4 j = min(input.joints, uint4(maxBone, maxBone, maxBone, maxBone));
        float4 w = max(input.weights, float4(0.0, 0.0, 0.0, 0.0));
        float wSum = w.x + w.y + w.z + w.w;
        if (wSum > 1e-6)
        {
            w /= wSum;
            float4 pos4 = float4(input.pos, 1.0);
            float4 nrm4 = float4(input.normal, 0.0);
            skinnedPos =
                (mul(pos4, WhaleSkinBones[j.x]) * w.x +
                 mul(pos4, WhaleSkinBones[j.y]) * w.y +
                 mul(pos4, WhaleSkinBones[j.z]) * w.z +
                 mul(pos4, WhaleSkinBones[j.w]) * w.w).xyz;
            skinnedNormal =
                mul(nrm4, WhaleSkinBones[j.x]).xyz * w.x +
                mul(nrm4, WhaleSkinBones[j.y]).xyz * w.y +
                mul(nrm4, WhaleSkinBones[j.z]).xyz * w.z +
                mul(nrm4, WhaleSkinBones[j.w]).xyz * w.w;
        }
    }
    float4 wp = mul(float4(skinnedPos, 1.0), WhaleMeshWorld);
    output.position = mul(wp, WhaleViewProj);
    output.worldPos = wp.xyz;
    float3 wn = mul(float4(skinnedNormal, 0.0), WhaleMeshWorld).xyz;
    output.worldNormal = normalize(wn + float3(0.0, 1e-5, 0.0));
    output.uv = input.uv;
    return output;
}
)HLSL";
}

std::string EngineScene3DPixelShader() {
    return R"HLSL(
struct GpuLight3D
{
    float4 posAndType;
    float4 dirAndRange;
    float4 colorAndIntensity;
    float4 spotParams;
};

cbuffer WhaleScene3D : register(b0)
{
    row_major float4x4 WhaleViewProj;
    float4 WhaleCameraPosAndAmbient;
    float4 WhaleFogColorAndEnabled;
    float4 WhaleFogParams;
    GpuLight3D WhaleLights[12];
};

cbuffer WhaleMeshObject3D : register(b1)
{
    row_major float4x4 WhaleMeshWorld;
    float4 WhaleMeshBaseColor;
    float4 WhaleMeshMaterialParams;
};

Texture2D WhaleMeshAlbedo : register(t0);
SamplerState WhaleMeshSampler : register(s0);

struct Mesh3DVertexOutput
{
    float4 position : SV_Position;
    float3 worldPos : TEXCOORD0;
    float3 worldNormal : TEXCOORD1;
    float2 uv : TEXCOORD2;
};

float4 WhaleScene3DPixel(Mesh3DVertexOutput input) : SV_Target
{
    float3 N = normalize(input.worldNormal);
    float3 V = normalize(WhaleCameraPosAndAmbient.xyz - input.worldPos);

    float4 texColor = WhaleMeshMaterialParams.z > 0.5
        ? WhaleMeshAlbedo.Sample(WhaleMeshSampler, input.uv)
        : float4(1.0, 1.0, 1.0, 1.0);
    float3 albedo = WhaleMeshBaseColor.rgb * texColor.rgb;
    float alpha = saturate(WhaleMeshBaseColor.a * texColor.a * WhaleMeshMaterialParams.w);

    float roughness = clamp(WhaleMeshMaterialParams.x, 0.05, 1.0);
    float shininess = lerp(128.0, 8.0, roughness);
    float specStrength = lerp(0.18, 0.75, clamp(WhaleMeshMaterialParams.y, 0.0, 1.0));

    float3 lit = albedo * WhaleCameraPosAndAmbient.w;
    int count = clamp((int)(WhaleFogParams.w + 0.5), 0, 12);

    [loop]
    for (int i = 0; i < count; ++i)
    {
        int lightType = (int)(WhaleLights[i].posAndType.w + 0.5);
        float3 lightColor = WhaleLights[i].colorAndIntensity.rgb * WhaleLights[i].colorAndIntensity.w;
        float3 L = float3(0.0, 1.0, 0.0);
        float atten = 1.0;

        if (lightType == 3)
        {
            // Directional
            L = normalize(-WhaleLights[i].dirAndRange.xyz);
        }
        else
        {
            float3 toLight = WhaleLights[i].posAndType.xyz - input.worldPos;
            float dist = max(length(toLight), 1e-4);
            L = toLight / dist;
            float range = WhaleLights[i].dirAndRange.w;
            if (range > 0.001)
            {
                float ratio = saturate(1.0 - dist / range);
                atten = ratio * ratio;
            }
            else
            {
                atten = 1.0 / (1.0 + 0.08 * dist * dist);
            }
            if (lightType == 1)
            {
                // Spot cone
                float3 spotDir = normalize(WhaleLights[i].dirAndRange.xyz);
                float cosAngle = dot(-L, spotDir);
                float outerC = WhaleLights[i].spotParams.y;
                float innerC = max(WhaleLights[i].spotParams.x, outerC + 1e-4);
                atten *= saturate((cosAngle - outerC) / (innerC - outerC));
            }
        }

        float ndotl = max(dot(N, L), 0.0);
        float3 H = normalize(L + V);
        float spec = pow(max(dot(N, H), 0.0), shininess) * specStrength;
        lit += (albedo * ndotl + spec) * lightColor * atten;
    }

    if (WhaleFogColorAndEnabled.w > 0.5)
    {
        float camDist = length(WhaleCameraPosAndAmbient.xyz - input.worldPos);
        float fogFactor = 0.0;
        if (WhaleFogParams.x < 0.5)
        {
            float denom = max(WhaleFogParams.z - WhaleFogParams.y, 1e-4);
            fogFactor = saturate((camDist - WhaleFogParams.y) / denom);
        }
        else
        {
            fogFactor = saturate(1.0 - exp(-max(WhaleFogParams.y, 0.0) * camDist));
        }
        lit = lerp(lit, WhaleFogColorAndEnabled.rgb, fogFactor);
    }

    return float4(saturate(lit), alpha);
}
)HLSL";
}

bool CompileShader(
    std::string_view source,
    std::string_view entry,
    const char* target,
    ComPtr<ID3DBlob>* bytecode,
    std::wstring* error) {
    if (!bytecode) return Fail(error, L"Shader output is null.");
    bytecode->Reset();
    ComPtr<ID3DBlob> diagnostics;
    const UINT flags = D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3;
    const HRESULT hr = D3DCompile(
        source.data(), source.size(), "WhaleScene", nullptr, nullptr,
        std::string(entry).c_str(), target, flags, 0,
        bytecode->GetAddressOf(), diagnostics.GetAddressOf());
    if (FAILED(hr)) {
        std::wstring message = L"HLSL compile failed";
        if (diagnostics && diagnostics->GetBufferPointer() && diagnostics->GetBufferSize()) {
            message += L": ";
            message += Utf8Diagnostic(diagnostics->GetBufferPointer(), diagnostics->GetBufferSize());
        }
        return Fail(error, std::move(message));
    }
    if (error) error->clear();
    return true;
}

struct alignas(16) FrameConstants {
    float time{};
    float deltaTime{};
    float resolution[2]{};
    float mousePosition[2]{};
    float mouseVelocity[2]{};
    float audioVolume{};
    float audioBass{};
    float audioMid{};
    float audioTreble{};
};
static_assert(sizeof(FrameConstants) == 48);

struct alignas(16) ObjectConstants {
    float world[16]{};
    float color[4]{1.0f, 1.0f, 1.0f, 1.0f};
    float size[2]{};
    float opacity{1.0f};
    // Maps to WhaleObjectReserved0 in WhaleShaderContract ABI v1.
    // Encodes premultiplyAlpha + hasMask + maskChannel via PackSpriteObjectFlags.
    float objectFlags{0.0f};
};
static_assert(sizeof(ObjectConstants) == 96);
static_assert(sizeof(WhaleGpuParameterBlock) == 16 * 16);

struct alignas(16) SpriteEffectConstants {
    std::uint32_t kind{};
    float strength{};
    float speed{};
    float frequency{};
    float param0{};
    float param1{};
    float focus{0.5f};
    float hasMask{0.0f};
};
static_assert(sizeof(SpriteEffectConstants) == 32);

} // namespace

struct WhaleSceneD3D11Renderer::Impl {
    struct PreparedSprite {
        const SceneNodeDefinition* node{};
        const SceneComponentDefinition* component{};
        const MaterialDefinition* material{};
        SpriteDrawPath drawPath{SpriteDrawPath::SolidColor};
        SpriteBlendMode blendMode{SpriteBlendMode::Normal};
        SpriteMaskChannel maskChannel{SpriteMaskChannel::Luma};
        SpriteEffectKind effectKind{SpriteEffectKind::None};
        std::wstring textureAssetId;
        std::wstring videoAssetId;
        bool videoLoop{true};
        double videoPlaybackRate{1.0};
        std::wstring maskTextureAssetId;
        bool vertexUsesQuad{true};
        ComPtr<ID3D11VertexShader> customVertexShader;
        ComPtr<ID3D11PixelShader> customPixelShader;
        std::array<ComPtr<ID3D11ShaderResourceView>, 16> textureViews;
        std::unique_ptr<WhaleD3D11VideoTexture> videoTexture;
        // WE-D2: Optional 2D Puppet control-point deformed grid.
        PuppetMeshConfig puppetConfig{};
        PuppetSpringState puppetSpring{};
        ComPtr<ID3D11Buffer> puppetVertexBuffer;
        ComPtr<ID3D11Buffer> puppetIndexBuffer;
        UINT puppetIndexCount{0};
        std::vector<PuppetMeshVertex> puppetVertices;
    };

    // WE-D1: Prepared 3D mesh entry for spatial:3d scenes.
    struct PreparedMesh3D {
        const SceneNodeDefinition* node{};
        const SceneComponentDefinition* component{};
        std::wstring meshAssetId;
        std::wstring primitiveName;
        std::wstring textureAssetId;
        LoadedMesh3D cpuMesh;
        ComPtr<ID3D11Buffer> vertexBuffer;
        ComPtr<ID3D11Buffer> indexBuffer;
        UINT indexCount{0};
        ComPtr<ID3D11ShaderResourceView> textureView;
        Color4 baseColor{0.85, 0.88, 0.94, 1.0};
        float roughness{0.45f};
        float metallic{0.15f};
        int animationClipIndex{0};
        std::string animationClipName;
        float animationSpeed{1.0f};
        bool animationLoop{true};
    };

    HWND window{};
    LoadedWhaleContentPackage package;
    ContentDefinition contentDefinition;
    SceneRuntimeDefinition definition;
    WhaleAssetDatabase assets;
    WhaleSceneRuntime runtime;
    ContentDataValues hostData;
    WhaleParticleRuntime particleRuntime;
    WhaleD3D11ParticleRenderer particleRenderer;
    std::vector<PreparedSprite> sprites;
    std::vector<PreparedMesh3D> meshes3D;

    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IDXGISwapChain> swapChain;
    ComPtr<ID3D11RenderTargetView> backbufferRenderTargetView;
    ComPtr<ID3D11Texture2D> depthStencilTexture;
    ComPtr<ID3D11DepthStencilView> depthStencilView;
    ComPtr<ID3D11DepthStencilState> depthStencilState3D;
    ComPtr<ID3D11RasterizerState> rasterizerState3D;
    WhaleD3D11RenderTargetPool renderTargets;

    ComPtr<ID3D11VertexShader> fullscreenVertexShader;
    ComPtr<ID3D11VertexShader> builtinSceneVertexShader;
    ComPtr<ID3D11VertexShader> puppetVertexShader;
    ComPtr<ID3D11InputLayout> puppetInputLayout;
    ComPtr<ID3D11VertexShader> scene3DVertexShader;
    ComPtr<ID3D11PixelShader> scene3DPixelShader;
    ComPtr<ID3D11InputLayout> scene3DInputLayout;
    ComPtr<ID3D11PixelShader> builtinSolidPixelShader;
    ComPtr<ID3D11PixelShader> builtinTexturedPixelShader;
    ComPtr<ID3D11PixelShader> builtinEffectPixelShader;
    ComPtr<ID3D11PixelShader> copyPixelShader;
    std::array<ComPtr<ID3D11PixelShader>, kPostProcessEffectCount> postProcessShaders;
    ComPtr<ID3D11Buffer> frameBuffer;
    ComPtr<ID3D11Buffer> objectBuffer;
    ComPtr<ID3D11Buffer> parameterBuffer;
    ComPtr<ID3D11Buffer> postProcessBuffer;
    ComPtr<ID3D11Buffer> effectBuffer;
    ComPtr<ID3D11Buffer> scene3DBuffer;
    ComPtr<ID3D11Buffer> meshObject3DBuffer;
    ComPtr<ID3D11Buffer> meshSkin3DBuffer;
    GpuMeshSkin3DConstants meshSkin3DScratch{};
    std::vector<Mat4RowMajor> skinPaletteScratch;
    ComPtr<ID3D11SamplerState> linearSampler;
    ComPtr<ID3D11RasterizerState> scissorRasterizerState;
    std::array<ComPtr<ID3D11BlendState>, kSpriteBlendModeCount> blendStates;
    std::unordered_map<std::wstring, ComPtr<ID3D11ShaderResourceView>> textureCache;
    std::vector<ComPtr<ID3D11ShaderResourceView>> emitterTextures;

    SwapChainColorProfile activeColorProfile{SwapChainColorProfile::SdrBgra8};
    ShaderExecutionGuard shaderGuard{};

    PostProcessRenderPlan postProcessPlan;
    RenderGraphDefinition renderGraph;
    CompiledRenderGraph compiledGraph;
    std::wstring lastError;
    unsigned width{};
    unsigned height{};
    float previousTime{};
    bool hasPreviousTime{};
    POINT previousMouse{};
    bool hasPreviousMouse{};
    // 文字叠加只有 D2D/DirectWrite 一条路;工厂建一次,不随帧重建。
    ComPtr<ID2D1Factory> textD2DFactory;
    ComPtr<IDWriteFactory> textDWrite;
    WhalePackageFontBundle packageFonts;
    bool hasProgrammableMaterial{};
    bool loaded{};

    bool Error(std::wstring* error, std::wstring message) {
        lastError = std::move(message);
        if (error) *error = lastError;
        return false;
    }

    void UnbindShaderResources() noexcept {
        if (!context) return;
        ID3D11ShaderResourceView* nullViews[16]{};
        context->VSSetShaderResources(0, 16, nullViews);
        context->PSSetShaderResources(0, 16, nullViews);
    }

    void SetViewport(unsigned targetWidth, unsigned targetHeight) noexcept {
        D3D11_VIEWPORT viewport{};
        viewport.Width = static_cast<float>(targetWidth);
        viewport.Height = static_cast<float>(targetHeight);
        viewport.MinDepth = 0.0f;
        viewport.MaxDepth = 1.0f;
        context->RSSetViewports(1, &viewport);
    }

    bool BuildRenderGraph(std::wstring* error) {
        postProcessPlan = {};
        std::wstring compileError;
        if (!WhalePostProcessCompiler::Build(definition, hasProgrammableMaterial, &postProcessPlan, &compileError))
            return Error(error, compileError.empty() ? L"Cannot compile Whale Scene post-process render graph." : compileError);
        renderGraph = postProcessPlan.graph;
        compiledGraph = postProcessPlan.compiledGraph;
        return true;
    }

    bool CreateDeviceAndSwapChain(std::wstring* error) {
        RECT rect{};
        if (!GetClientRect(window, &rect)) return Error(error, L"Cannot query D3D11 scene surface size.");
        width = static_cast<unsigned>(std::max<LONG>(1, rect.right - rect.left));
        height = static_cast<unsigned>(std::max<LONG>(1, rect.bottom - rect.top));

        DXGI_SWAP_CHAIN_DESC desc{};
        desc.BufferDesc.Width = width;
        desc.BufferDesc.Height = height;
        desc.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 1;
        desc.OutputWindow = window;
        desc.Windowed = TRUE;
        desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

        constexpr D3D_FEATURE_LEVEL levels[] = {
            D3D_FEATURE_LEVEL_11_1,
            D3D_FEATURE_LEVEL_11_0,
            D3D_FEATURE_LEVEL_10_1,
            D3D_FEATURE_LEVEL_10_0,
        };
        D3D_FEATURE_LEVEL selected{};
        const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;

        auto create = [&](D3D_DRIVER_TYPE driver) {
            device.Reset();
            context.Reset();
            swapChain.Reset();
            return D3D11CreateDeviceAndSwapChain(
                nullptr, driver, nullptr, flags,
                levels, static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION,
                &desc, swapChain.GetAddressOf(), device.GetAddressOf(), &selected,
                context.GetAddressOf());
        };

        HRESULT hr = create(D3D_DRIVER_TYPE_HARDWARE);
        if (FAILED(hr)) hr = create(D3D_DRIVER_TYPE_WARP);
        if (FAILED(hr)) return Error(error, L"Cannot create D3D11 device/swap-chain for Whale Scene.");

        // WE-D3: Opt-in HDR swap-chain color space negotiation when declared by the scene
        // and supported by the display output (SDR BGRA8 remains default for zero drift).
        activeColorProfile = SwapChainColorProfile::SdrBgra8;
        bool hdrRequested = false;
        if (const auto* root = WhaleSceneModel::FindNode(definition.scene, definition.scene.rootNodeId)) {
            if (const auto* tf = FindTransform(*root)) {
                hdrRequested = ReadBool(runtime.GetProperty(PropertyAddress{tf->id, L"enableHdr"}), false);
            }
        }
#if defined(WHALEDESK_HAS_DXGI16)
        if (hdrRequested && swapChain) {
            HdrDisplayCapability displayCap{};
            ComPtr<IDXGIOutput> output;
            if (SUCCEEDED(swapChain->GetContainingOutput(output.GetAddressOf())) && output) {
                ComPtr<IDXGIOutput6> output6;
                if (SUCCEEDED(output.As(&output6)) && output6) {
                    DXGI_OUTPUT_DESC1 outDesc{};
                    if (SUCCEEDED(output6->GetDesc1(&outDesc))) {
                        displayCap.monitorSupportsHdr =
                            (outDesc.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020);
                        displayCap.maxLuminanceNits = outDesc.MaxLuminance;
                    }
                }
            }
            const auto negotiated = NegotiateSwapChainColorProfile(hdrRequested, displayCap, true);
            if (negotiated == SwapChainColorProfile::HdrScRgbFp16) {
                ComPtr<IDXGISwapChain3> sc3;
                if (SUCCEEDED(swapChain.As(&sc3)) && sc3) {
                    UINT support = 0;
                    if (SUCCEEDED(sc3->CheckColorSpaceSupport(
                            DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709, &support)) &&
                        (support & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT) != 0 &&
                        SUCCEEDED(swapChain->ResizeBuffers(
                            0, width, height, DXGI_FORMAT_R16G16B16A16_FLOAT, 0)) &&
                        SUCCEEDED(sc3->SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709))) {
                        activeColorProfile = SwapChainColorProfile::HdrScRgbFp16;
                    }
                }
            }
        }
#else
        (void)hdrRequested;
#endif

        if (!CreateBackbuffer(error)) return false;
        if (definition.scene.spatial == SceneSpatialMode::ThreeD && !CreateDepthBuffer(error)) return false;

        std::wstring poolError;
        if (!renderTargets.Build(device.Get(), renderGraph, width, height, &poolError))
            return Error(error, poolError.empty() ? L"Cannot build Whale Scene render targets." : poolError);
        return true;
    }

    bool CreateDepthBuffer(std::wstring* error) {
        depthStencilView.Reset();
        depthStencilTexture.Reset();
        D3D11_TEXTURE2D_DESC depthDesc{};
        depthDesc.Width = width;
        depthDesc.Height = height;
        depthDesc.MipLevels = 1;
        depthDesc.ArraySize = 1;
        depthDesc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
        depthDesc.SampleDesc.Count = 1;
        depthDesc.Usage = D3D11_USAGE_DEFAULT;
        depthDesc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        if (FAILED(device->CreateTexture2D(&depthDesc, nullptr, depthStencilTexture.GetAddressOf())))
            return Error(error, L"Cannot create 3D depth-stencil texture.");
        if (FAILED(device->CreateDepthStencilView(depthStencilTexture.Get(), nullptr, depthStencilView.GetAddressOf())))
            return Error(error, L"Cannot create 3D depth-stencil view.");
        return true;
    }

    // Copies the scene colour target out of the GPU into CPU-visible BGRA.
    //
    // This exists for the same reason Runtime() does: something the host (or a test)
    // needs lives inside the renderer. Before this existed, "the textured sprite path
    // draws" was a compile-and-link fact only — the D3D11 renderer had no way to say
    // what it had actually drawn, so nothing could assert it.
    //
    // It reads the render graph's final colour resource, not the swap chain's back
    // buffer. With no particle/post-process pass that is scene-color; otherwise it is
    // particle-color or the last post-process output. The back buffer's contents are
    // undefined after Present returns, while Draw() has already Presented by the time
    // a caller can call this.
    bool ReadBackPixels(std::vector<unsigned char>* bgra, unsigned* width, unsigned* height,
                        std::wstring* error) {
        if (!bgra || !width || !height) return Error(error, L"Read-back output is null.");
        *width = 0;
        *height = 0;
        bgra->clear();
        if (!device || !context) return Error(error, L"Whale Scene D3D11 renderer is not loaded.");

        const std::wstring_view readbackId = postProcessPlan.finalColorResourceId.empty()
            ? kSceneColorResource
            : std::wstring_view(postProcessPlan.finalColorResourceId.data(),
                                postProcessPlan.finalColorResourceId.size());
        const auto* finalColor = renderTargets.Find(readbackId);
        if (!finalColor || !finalColor->RenderTargetView())
            return Error(error, L"Whale Scene render graph has no final colour target to read back.");

        // Read the texture directly rather than going through the view's GetResource:
        // mingw's d3d11.h declares ID3D11View::GetResource as returning void (the real SDK
        // returns HRESULT), so that route does not even compile there. Texture() sits
        // beside RenderTargetView() and ShaderResourceView() anyway.
        //
        // A raw pointer on purpose. The pool owns this texture and outlives the call, so
        // there is nothing to hold a reference to; assigning it into a ComPtr would attach
        // without AddRef, which is correct today and a dangling pointer the day someone
        // lets the ComPtr outlive the function.
        ID3D11Texture2D* source = finalColor->Texture();
        if (!source) return Error(error, L"Whale Scene final colour target has no texture to read back.");

        D3D11_TEXTURE2D_DESC from{};
        source->GetDesc(&from);
        // 32-bit BGRA is the only format the pool builds (WhaleD3D11RenderPolicy refuses
        // anything else), so this is asserting the invariant rather than handling a case.
        // If it ever widens, guessing 4 bytes per pixel would be a silent corruption.
        if (from.Format != DXGI_FORMAT_B8G8R8A8_UNORM && from.Format != DXGI_FORMAT_R8G8B8A8_UNORM)
            return Error(error, L"Whale Scene colour target is not a 32-bit RGBA format.");

        D3D11_TEXTURE2D_DESC stagingDesc = from;
        stagingDesc.Usage = D3D11_USAGE_STAGING;
        stagingDesc.BindFlags = 0;
        stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        stagingDesc.MiscFlags = 0;
        // A staging texture cannot be multisampled. The scene target is not, but stating
        // it beats inheriting a sample count and failing deep inside CreateTexture2D.
        stagingDesc.SampleDesc.Count = 1;
        stagingDesc.SampleDesc.Quality = 0;

        ComPtr<ID3D11Texture2D> staging;
        if (FAILED(device->CreateTexture2D(&stagingDesc, nullptr, staging.GetAddressOf())))
            return Error(error, L"Cannot create a staging texture to read the Whale Scene back.");

        context->CopyResource(staging.Get(), source);

        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)))
            // Nothing was mapped, so there is nothing to unmap. Calling Unmap here would
            // be the classic "clean up what I did not acquire".
            return Error(error, L"Cannot map the Whale Scene staging texture.");

        const std::size_t rowBytes = static_cast<std::size_t>(from.Width) * 4u;
        bgra->resize(rowBytes * static_cast<std::size_t>(from.Height));
        const auto* rows = static_cast<const std::uint8_t*>(mapped.pData);
        // RowPitch is not necessarily rowBytes: the driver may pad rows for alignment,
        // so each row is copied from its own offset rather than treating the texture as
        // one tightly packed block.
        for (UINT y = 0; y < from.Height; ++y) {
            std::memcpy(bgra->data() + static_cast<std::size_t>(y) * rowBytes,
                        rows + static_cast<std::size_t>(y) * mapped.RowPitch, rowBytes);
        }
        context->Unmap(staging.Get(), 0);

        *width = from.Width;
        *height = from.Height;
        if (error) error->clear();
        return true;
    }

    bool CreateBackbuffer(std::wstring* error) {
        backbufferRenderTargetView.Reset();
        ComPtr<ID3D11Texture2D> backbuffer;
        if (FAILED(swapChain->GetBuffer(0, IID_PPV_ARGS(backbuffer.GetAddressOf()))))
            return Error(error, L"Cannot obtain Whale Scene D3D11 backbuffer.");
        if (FAILED(device->CreateRenderTargetView(
                backbuffer.Get(), nullptr, backbufferRenderTargetView.GetAddressOf())))
            return Error(error, L"Cannot create Whale Scene D3D11 backbuffer render target.");
        return true;
    }

    bool CreateConstantBuffer(UINT size, ID3D11Buffer** output, std::wstring* error) {
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = (size + 15u) & ~15u;
        desc.Usage = D3D11_USAGE_DYNAMIC;
        desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(device->CreateBuffer(&desc, nullptr, output)))
            return Error(error, L"Cannot create Whale Scene constant buffer.");
        return true;
    }

    bool CreateStates(std::wstring* error) {
        if (!CreateConstantBuffer(sizeof(FrameConstants), frameBuffer.GetAddressOf(), error)) return false;
        if (!CreateConstantBuffer(sizeof(ObjectConstants), objectBuffer.GetAddressOf(), error)) return false;
        if (!CreateConstantBuffer(sizeof(WhaleGpuParameterBlock), parameterBuffer.GetAddressOf(), error)) return false;
        if (!CreateConstantBuffer(sizeof(WhalePostProcessConstants), postProcessBuffer.GetAddressOf(), error)) return false;
        if (!CreateConstantBuffer(sizeof(SpriteEffectConstants), effectBuffer.GetAddressOf(), error)) return false;
        if (!CreateConstantBuffer(sizeof(GpuScene3DConstants), scene3DBuffer.GetAddressOf(), error)) return false;
        if (!CreateConstantBuffer(sizeof(GpuMeshObject3DConstants), meshObject3DBuffer.GetAddressOf(), error)) return false;
        if (!CreateConstantBuffer(sizeof(GpuMeshSkin3DConstants), meshSkin3DBuffer.GetAddressOf(), error)) return false;

        D3D11_SAMPLER_DESC sampler{};
        sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sampler.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampler.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampler.MaxLOD = D3D11_FLOAT32_MAX;
        if (FAILED(device->CreateSamplerState(&sampler, linearSampler.GetAddressOf())))
            return Error(error, L"Cannot create Whale Scene sampler.");

        auto makeBlendState = [&](SpriteBlendMode mode,
                                  D3D11_BLEND srcColor, D3D11_BLEND dstColor,
                                  D3D11_BLEND srcAlpha, D3D11_BLEND dstAlpha) -> bool {
            D3D11_BLEND_DESC blend{};
            blend.RenderTarget[0].BlendEnable = TRUE;
            blend.RenderTarget[0].SrcBlend = srcColor;
            blend.RenderTarget[0].DestBlend = dstColor;
            blend.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
            blend.RenderTarget[0].SrcBlendAlpha = srcAlpha;
            blend.RenderTarget[0].DestBlendAlpha = dstAlpha;
            blend.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
            blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
            if (FAILED(device->CreateBlendState(
                    &blend, blendStates[SpriteBlendModeIndex(mode)].GetAddressOf())))
                return Error(error, L"Cannot create Whale Scene blend state.");
            return true;
        };

        if (!makeBlendState(SpriteBlendMode::Normal,
                            D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_INV_SRC_ALPHA,
                            D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA)) return false;
        if (!makeBlendState(SpriteBlendMode::Additive,
                            D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_ONE,
                            D3D11_BLEND_ZERO, D3D11_BLEND_ONE)) return false;
        if (!makeBlendState(SpriteBlendMode::Multiply,
                            D3D11_BLEND_DEST_COLOR, D3D11_BLEND_INV_SRC_ALPHA,
                            D3D11_BLEND_ZERO, D3D11_BLEND_ONE)) return false;
        if (!makeBlendState(SpriteBlendMode::Screen,
                            D3D11_BLEND_INV_DEST_COLOR, D3D11_BLEND_ONE,
                            D3D11_BLEND_ZERO, D3D11_BLEND_ONE)) return false;

        D3D11_RASTERIZER_DESC raster{};
        raster.FillMode = D3D11_FILL_SOLID;
        raster.CullMode = D3D11_CULL_NONE;
        raster.DepthClipEnable = TRUE;
        raster.ScissorEnable = TRUE;
        if (FAILED(device->CreateRasterizerState(&raster, scissorRasterizerState.GetAddressOf())))
            return Error(error, L"Cannot create Whale Scene scissor rasterizer state.");

        D3D11_RASTERIZER_DESC raster3D{};
        raster3D.FillMode = D3D11_FILL_SOLID;
        raster3D.CullMode = D3D11_CULL_NONE;
        raster3D.DepthClipEnable = TRUE;
        if (FAILED(device->CreateRasterizerState(&raster3D, rasterizerState3D.GetAddressOf())))
            return Error(error, L"Cannot create Whale Scene 3D rasterizer state.");

        D3D11_DEPTH_STENCIL_DESC dsDesc{};
        dsDesc.DepthEnable = TRUE;
        dsDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        dsDesc.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
        if (FAILED(device->CreateDepthStencilState(&dsDesc, depthStencilState3D.GetAddressOf())))
            return Error(error, L"Cannot create Whale Scene 3D depth-stencil state.");
        return true;
    }

    // Reads a sprite's own `texture` assetReference, without decoding anything: the
    // value may come from the live runtime (an animation driving it) or from the
    // declared default, and by this point we only need to know *whether* one exists.
    // Mirrors D2D's ResolveSpriteTexture, which reads the same property.
    AssetReference SpriteTextureReference(const SceneComponentDefinition& component) const {
        const auto* value = runtime.GetProperty(PropertyAddress{component.id, L"texture"});
        if (!value) {
            if (const auto* declared = FindComponentProperty(component, L"texture"))
                value = &declared->defaultValue;
        }
        const auto* reference = value ? std::get_if<AssetReference>(value) : nullptr;
        if (!reference || reference->id.empty()) return {};
        return *reference;
    }

    AssetReference SpriteMaskTextureReference(const SceneComponentDefinition& component) const {
        const auto* value = runtime.GetProperty(PropertyAddress{component.id, L"maskTexture"});
        if (!value) {
            if (const auto* declared = FindComponentProperty(component, L"maskTexture"))
                value = &declared->defaultValue;
        }
        const auto* reference = value ? std::get_if<AssetReference>(value) : nullptr;
        if (!reference || reference->id.empty()) return {};
        return *reference;
    }

    bool ResolveSpriteMaskChannelValue(
        const SceneComponentDefinition& component,
        SpriteMaskChannel* channel,
        std::wstring* error) const {
        if (channel) *channel = SpriteMaskChannel::Luma;
        const PropertyValue* value = runtime.GetProperty(PropertyAddress{component.id, L"maskChannel"});
        if (!value) {
            if (const auto* declared = FindComponentProperty(component, L"maskChannel"))
                value = &declared->defaultValue;
        }
        if (!value) return true;
        const auto* text = std::get_if<std::wstring>(value);
        if (!text) {
            if (error) *error = L"SpriteRenderer maskChannel must be a string: " + component.id;
            return false;
        }
        SpriteMaskChannel parsed = SpriteMaskChannel::Luma;
        if (!ParseSpriteMaskChannel(*text, &parsed)) {
            if (error) {
                *error = L"SpriteRenderer maskChannel must be luma, alpha, red, or invertLuma: " +
                    *text + L" (component " + component.id + L")";
            }
            return false;
        }
        if (channel) *channel = parsed;
        return true;
    }

    bool ResolveSpriteBlendModeValue(
        const SceneComponentDefinition& component,
        SpriteBlendMode* mode,
        std::wstring* error) const {
        if (mode) *mode = SpriteBlendMode::Normal;
        const PropertyValue* value = runtime.GetProperty(PropertyAddress{component.id, L"blendMode"});
        if (!value) {
            if (const auto* declared = FindComponentProperty(component, L"blendMode"))
                value = &declared->defaultValue;
        }
        if (!value) return true;
        const auto* text = std::get_if<std::wstring>(value);
        if (!text) {
            if (error) *error = L"SpriteRenderer blendMode must be a string: " + component.id;
            return false;
        }
        SpriteBlendMode parsed = SpriteBlendMode::Normal;
        if (!ParseSpriteBlendMode(*text, &parsed)) {
            if (error) {
                *error = L"SpriteRenderer blendMode must be normal, additive, multiply, or screen: " +
                    *text + L" (component " + component.id + L")";
            }
            return false;
        }
        if (mode) *mode = parsed;
        return true;
    }

    // Collects every visible SpriteRenderer in back-to-front painter's order and
    // resolves each one through the shared material policy so D3D11 and D2D agree on
    // every layer of a multi-sprite scene.
    AssetReference VideoLayerAssetReference(const SceneComponentDefinition& component) const {
        static constexpr const wchar_t* kVideoProps[2] = {L"video", L"source"};
        for (const wchar_t* propName : kVideoProps) {
            const auto* value = runtime.GetProperty(PropertyAddress{component.id, propName});
            if (!value) {
                if (const auto* declared = FindComponentProperty(component, propName))
                    value = &declared->defaultValue;
            }
            const auto* reference = value ? std::get_if<AssetReference>(value) : nullptr;
            if (reference && !reference->id.empty()) return *reference;
        }
        return {};
    }

    PuppetMeshConfig ReadPuppetConfig(const SceneComponentDefinition& component) const noexcept {
        PuppetMeshConfig cfg{};
        auto readProp = [&](std::wstring_view name) -> const PropertyValue* {
            if (const auto* live = runtime.GetProperty(PropertyAddress{component.id, std::wstring(name)}))
                return live;
            if (const auto* declared = FindComponentProperty(component, name))
                return &declared->defaultValue;
            return nullptr;
        };
        const std::wstring modeText = ReadString(readProp(L"puppetMode"));
        PuppetMotionMode mode = PuppetMotionMode::None;
        if (ParsePuppetMotionMode(modeText, &mode)) cfg.mode = mode;
        cfg.gridCols = static_cast<std::uint32_t>(std::max<std::int64_t>(2, ReadInt(readProp(L"puppetCols"), 12)));
        cfg.gridRows = static_cast<std::uint32_t>(std::max<std::int64_t>(2, ReadInt(readProp(L"puppetRows"), 12)));
        cfg.amplitude = static_cast<float>(ReadFloat(readProp(L"puppetAmplitude"), 0.035));
        cfg.speed = static_cast<float>(ReadFloat(readProp(L"puppetSpeed"), 1.5));
        cfg.stiffness = static_cast<float>(ReadFloat(readProp(L"puppetStiffness"), 28.0));
        cfg.damping = static_cast<float>(ReadFloat(readProp(L"puppetDamping"), 6.0));
        cfg.pinX = static_cast<float>(ReadFloat(readProp(L"puppetPinX"), 0.5));
        cfg.pinY = static_cast<float>(ReadFloat(readProp(L"puppetPinY"), 0.5));
        cfg.radius = static_cast<float>(ReadFloat(readProp(L"puppetRadius"), 0.45));
        return ClampPuppetConfig(cfg);
    }

    bool ResolveSceneMeshes3D(std::wstring* error) {
        meshes3D.clear();
        if (definition.scene.spatial != SceneSpatialMode::ThreeD) return true;

        auto loadMeshData = [&](const std::wstring& assetId, const std::wstring& primitive, LoadedMesh3D* out) -> bool {
            if (!assetId.empty()) {
                const auto* asset = assets.Find(assetId);
                if (!asset || asset->type != AssetType::Mesh) {
                    return Error(error, L"3D mesh asset is missing or not a Mesh asset: " + assetId);
                }
                std::wstring ext = asset->resolvedPath.extension().wstring();
                for (wchar_t& ch : ext) ch = static_cast<wchar_t>(std::towlower(ch));
                const std::string bytes = ReadTextFile(asset->resolvedPath, 32u * 1024u * 1024u);
                if (ext == L".obj") {
                    if (!ParseObjMesh(bytes, out))
                        return Error(error, L"Failed to parse Wavefront .obj mesh: " + assetId);
                    return true;
                }
                if (ext == L".glb" || ext == L".vrm") {
                    if (!ParseGlbMesh(reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size(), out))
                        return Error(error, L"Failed to parse glTF .glb/.vrm mesh: " + assetId);
                    return true;
                }
                *out = BuildPrimitiveCubeMesh(0.6f);
                return true;
            }
            if (primitive == L"sphere") { *out = BuildPrimitiveSphereMesh(); return true; }
            if (primitive == L"plane") { *out = BuildPrimitivePlaneMesh(); return true; }
            *out = BuildPrimitiveCubeMesh(0.6f);
            return true;
        };

        for (const auto& node : definition.scene.nodes) {
            if (!IsNodeEffectivelyEnabled(definition.scene, node)) continue;
            for (const auto& comp : node.components) {
                std::wstring meshAssetId;
                std::wstring primitiveName;
                std::wstring texAssetId;
                Color4 baseColor{0.85, 0.88, 0.94, 1.0};
                float roughness = 0.45f;
                float metallic = 0.15f;

                if (const auto* p = FindComponentProperty(comp, L"meshAsset")) {
                    if (const auto* ref = std::get_if<AssetReference>(&p->defaultValue)) meshAssetId = ref->id;
                }
                if (const auto* p = FindComponentProperty(comp, L"meshPrimitive")) {
                    primitiveName = ReadString(&p->defaultValue);
                }
                if (meshAssetId.empty() && primitiveName.empty()) continue;

                if (const auto* p = FindComponentProperty(comp, L"texture")) {
                    if (const auto* ref = std::get_if<AssetReference>(&p->defaultValue)) texAssetId = ref->id;
                }
                if (const auto* p = FindComponentProperty(comp, L"baseColor")) {
                    baseColor = ReadColor(&p->defaultValue, baseColor);
                } else if (const auto* p2 = FindComponentProperty(comp, L"tint")) {
                    baseColor = ReadColor(&p2->defaultValue, baseColor);
                }
                if (const auto* p = FindComponentProperty(comp, L"roughness"))
                    roughness = static_cast<float>(std::clamp(ReadFloat(&p->defaultValue, 0.45), 0.05, 1.0));
                if (const auto* p = FindComponentProperty(comp, L"metallic"))
                    metallic = static_cast<float>(std::clamp(ReadFloat(&p->defaultValue, 0.15), 0.0, 1.0));

                int animationClipIndex = 0;
                std::string animationClipName;
                float animationSpeed = 1.0f;
                bool animationLoop = true;
                if (const auto* p = FindComponentProperty(comp, L"animationClip")) {
                    if (const auto* s = std::get_if<std::wstring>(&p->defaultValue)) {
                        animationClipName = whaledesk::utf8::WideToUtf8(*s);
                    } else if (const auto* iv = std::get_if<std::int64_t>(&p->defaultValue)) {
                        animationClipIndex = static_cast<int>(*iv);
                    }
                }
                if (const auto* p = FindComponentProperty(comp, L"animationSpeed"))
                    animationSpeed = static_cast<float>(std::clamp(ReadFloat(&p->defaultValue, 1.0), -4.0, 4.0));
                if (const auto* p = FindComponentProperty(comp, L"animationLoop"))
                    animationLoop = ReadBool(&p->defaultValue, true);

                PreparedMesh3D entry;
                entry.node = &node;
                entry.component = &comp;
                entry.meshAssetId = meshAssetId;
                entry.primitiveName = primitiveName;
                entry.textureAssetId = texAssetId;
                entry.baseColor = baseColor;
                entry.roughness = roughness;
                entry.metallic = metallic;
                entry.animationClipIndex = animationClipIndex;
                entry.animationClipName = std::move(animationClipName);
                entry.animationSpeed = animationSpeed;
                entry.animationLoop = animationLoop;
                if (!loadMeshData(meshAssetId, primitiveName, &entry.cpuMesh)) return false;
                meshes3D.push_back(std::move(entry));
            }
        }

        if (meshes3D.empty()) {
            const auto* root = WhaleSceneModel::FindNode(definition.scene, definition.scene.rootNodeId);
            if (!root && !definition.scene.nodes.empty()) root = &definition.scene.nodes.front();
            std::wstring firstMeshId;
            for (const auto& a : definition.scene.assets) {
                if (a.type == AssetType::Mesh) { firstMeshId = a.id; break; }
            }
            if (root && !firstMeshId.empty()) {
                PreparedMesh3D entry;
                entry.node = root;
                entry.meshAssetId = firstMeshId;
                if (!loadMeshData(firstMeshId, L"", &entry.cpuMesh)) return false;
                meshes3D.push_back(std::move(entry));
            } else if (root && sprites.empty()) {
                PreparedMesh3D entry;
                entry.node = root;
                entry.primitiveName = L"cube";
                entry.cpuMesh = BuildPrimitiveCubeMesh(0.6f);
                meshes3D.push_back(std::move(entry));
            }
        }
        return true;
    }

    bool ResolveSceneSprites(std::wstring* error) {
        sprites.clear();
        hasProgrammableMaterial = false;
        const auto visible = CollectVisibleDrawableLayers(definition.scene);
        if (visible.empty() && definition.scene.spatial != SceneSpatialMode::ThreeD)
            return Error(error, L"Scene has no SpriteRenderer or VideoRenderer for the D3D11 backend.");

        sprites.reserve(visible.size());
        for (const auto& item : visible) {
            if (!item.node || !item.component) continue;

            if (item.component->kind == ComponentKind::VideoRenderer) {
                const auto videoRef = VideoLayerAssetReference(*item.component);
                if (videoRef.id.empty())
                    return Error(error, L"VideoRenderer requires a non-empty video assetReference: " + item.component->id);
                SpriteBlendMode blendMode = SpriteBlendMode::Normal;
                if (!ResolveSpriteBlendModeValue(*item.component, &blendMode, error)) return false;
                const auto maskTexture = SpriteMaskTextureReference(*item.component);
                SpriteMaskChannel maskChannel = SpriteMaskChannel::Luma;
                if (!ResolveSpriteMaskChannelValue(*item.component, &maskChannel, error)) return false;
                const SpriteEffectKind effectKind = DeclaredSpriteEffectKind(*item.component);

                bool loop = true;
                if (const auto* lp = FindComponentProperty(*item.component, L"loop")) {
                    if (const auto* b = std::get_if<bool>(&lp->defaultValue)) loop = *b;
                }
                double rate = 1.0;
                if (const auto* rp = FindComponentProperty(*item.component, L"playbackRate")) {
                    if (const auto* r = std::get_if<double>(&rp->defaultValue); r && std::isfinite(*r))
                        rate = std::clamp(*r, 0.1, 4.0);
                }

                PreparedSprite prepared;
                prepared.node = item.node;
                prepared.component = item.component;
                prepared.drawPath = SpriteDrawPath::SpriteTexture;
                prepared.blendMode = blendMode;
                prepared.maskChannel = maskChannel;
                prepared.effectKind = effectKind;
                prepared.videoAssetId = videoRef.id;
                prepared.videoLoop = loop;
                prepared.videoPlaybackRate = rate;
                prepared.maskTextureAssetId = maskTexture.id;
                sprites.push_back(std::move(prepared));
                continue;
            }

            const auto materialId = MaterialIdFor(*item.component, runtime);
            const auto texture = SpriteTextureReference(*item.component);

            SpriteMaterialInput input;
            input.materialId = materialId;
            input.sceneMaterials = &definition.materials;
            input.textureAssetId = texture.id;
            input.componentId = item.component->id;

            const MaterialDefinition* resolved = nullptr;
            SpriteDrawPath path = SpriteDrawPath::SolidColor;
            if (!ResolveSpriteDrawPath(input, /*backendHasShaderPath=*/true, &resolved, &path, error))
                return false;

            SpriteBlendMode blendMode = SpriteBlendMode::Normal;
            if (!ResolveSpriteBlendModeValue(*item.component, &blendMode, error))
                return false;

            const auto maskTexture = SpriteMaskTextureReference(*item.component);
            SpriteMaskChannel maskChannel = SpriteMaskChannel::Luma;
            if (!ResolveSpriteMaskChannelValue(*item.component, &maskChannel, error))
                return false;

            const SpriteEffectKind effectKind = DeclaredSpriteEffectKind(*item.component);

            PreparedSprite prepared;
            prepared.node = item.node;
            prepared.component = item.component;
            prepared.material = resolved;
            prepared.drawPath = path;
            prepared.blendMode = blendMode;
            prepared.maskChannel = maskChannel;
            prepared.effectKind = effectKind;
            prepared.puppetConfig = ReadPuppetConfig(*item.component);
            prepared.textureAssetId = texture.id;
            prepared.maskTextureAssetId = maskTexture.id;
            if (path == SpriteDrawPath::ProgrammableMaterial) hasProgrammableMaterial = true;
            sprites.push_back(std::move(prepared));
        }
        return !sprites.empty() || definition.scene.spatial == SceneSpatialMode::ThreeD;
    }

    bool LoadCachedImageTexture(
        const std::wstring& assetId,
        const wchar_t* missingPrefix,
        const wchar_t* nonImagePrefix,
        ComPtr<ID3D11ShaderResourceView>& target,
        std::wstring* error) {
        const auto* asset = assets.Find(assetId);
        if (!asset) return Error(error, std::wstring(missingPrefix) + assetId);
        if (asset->type != AssetType::Image)
            return Error(error, std::wstring(nonImagePrefix) + assetId);

        if (const auto cached = textureCache.find(assetId); cached != textureCache.end()) {
            target = cached->second;
            return true;
        }

        ComPtr<ID3D11ShaderResourceView> loadedView;
        std::wstring loadError;
        if (!WhaleD3D11TextureLoader::LoadImageW(
                device.Get(), asset->resolvedPath, loadedView.GetAddressOf(), &loadError))
            return Error(error, loadError);
        textureCache.emplace(assetId, loadedView);
        target = std::move(loadedView);
        return true;
    }

    bool CreateTextures(std::wstring* error) {
        textureCache.clear();
        for (auto& sprite : sprites) {
            for (auto& view : sprite.textureViews) view.Reset();
            sprite.videoTexture.reset();
            if (!sprite.videoAssetId.empty()) {
                const auto* asset = assets.Find(sprite.videoAssetId);
                if (!asset)
                    return Error(error, L"VideoRenderer video asset is missing from the package: " + sprite.videoAssetId);
                if (asset->type != AssetType::Video)
                    return Error(error, L"VideoRenderer video must reference a Video asset: " + sprite.videoAssetId);
                auto videoTex = std::make_unique<WhaleD3D11VideoTexture>();
                std::wstring videoError;
                if (!videoTex->Initialize(device.Get(), asset->resolvedPath, &videoError))
                    return Error(error, videoError);
                sprite.textureViews[static_cast<std::size_t>(WhaleShaderContract::kInputTextureRegister)] =
                    videoTex->ShaderResourceView();
                sprite.videoTexture = std::move(videoTex);
            } else if (sprite.drawPath == SpriteDrawPath::SpriteTexture) {
                // t0 is where the builtin textured pixel shader samples. It is also the slot a
                // programmable material would use for `input`, which is why the two are mutually
                // exclusive and why this can only run on the non-programmable branch.
                if (!LoadCachedImageTexture(
                        sprite.textureAssetId,
                        L"SpriteRenderer texture asset is missing from the package: ",
                        L"SpriteRenderer texture must reference an Image asset: ",
                        sprite.textureViews[static_cast<std::size_t>(WhaleShaderContract::kInputTextureRegister)],
                        error))
                    return false;
            } else if (sprite.material) {
                for (const auto& binding : sprite.material->textures) {
                    const int registerIndex = TextureRegisterForSlot(binding.slot);
                    if (registerIndex < 0 || registerIndex >= static_cast<int>(sprite.textureViews.size()))
                        return Error(error, L"Unknown Whale Shader texture slot: " + binding.slot);
                    if (sprite.textureViews[static_cast<std::size_t>(registerIndex)])
                        return Error(error, L"Duplicate Whale Shader texture register: " + binding.slot);
                    if (!LoadCachedImageTexture(
                            binding.asset.id,
                            L"Material texture asset is missing: ",
                            L"D3D11 v1 texture binding currently accepts image assets only: ",
                            sprite.textureViews[static_cast<std::size_t>(registerIndex)],
                            error))
                        return false;
                }
            }
            if (!sprite.maskTextureAssetId.empty()) {
                constexpr auto kMaskSlot = static_cast<std::size_t>(WhaleShaderContract::kMaskTextureRegister);
                if (sprite.textureViews[kMaskSlot]) {
                    return Error(error,
                        L"SpriteRenderer maskTexture conflicts with material texture slot t1 (mask): " +
                        sprite.component->id);
                }
                if (!LoadCachedImageTexture(
                        sprite.maskTextureAssetId,
                        L"SpriteRenderer maskTexture asset is missing from the package: ",
                        L"SpriteRenderer maskTexture must reference an Image asset: ",
                        sprite.textureViews[kMaskSlot],
                        error))
                    return false;
            }
        }

        emitterTextures.clear();
        emitterTextures.resize(definition.particleEmitters.size());
        for (std::size_t i = 0; i < definition.particleEmitters.size(); ++i) {
            const auto& emitter = definition.particleEmitters[i];
            if (emitter.mode != ParticleEmitterMode::Simulated || emitter.textureAssetId.empty()) continue;
            if (!LoadCachedImageTexture(
                    emitter.textureAssetId,
                    L"Particle emitter textureAssetId is missing from the package: ",
                    L"Particle emitter textureAssetId must reference an Image asset: ",
                    emitterTextures[i],
                    error))
                return false;
        }

        // WE-D1: Upload 3D mesh GPU buffers & optional albedo textures.
        for (auto& mesh : meshes3D) {
            mesh.vertexBuffer.Reset();
            mesh.indexBuffer.Reset();
            mesh.indexCount = 0;
            if (!mesh.cpuMesh.Valid()) continue;

            D3D11_BUFFER_DESC vbDesc{};
            vbDesc.ByteWidth = static_cast<UINT>(mesh.cpuMesh.vertices.size() * sizeof(MeshVertex3D));
            vbDesc.Usage = D3D11_USAGE_IMMUTABLE;
            vbDesc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
            D3D11_SUBRESOURCE_DATA vbData{};
            vbData.pSysMem = mesh.cpuMesh.vertices.data();
            if (FAILED(device->CreateBuffer(&vbDesc, &vbData, mesh.vertexBuffer.GetAddressOf())))
                return Error(error, L"Cannot create 3D mesh vertex buffer.");

            D3D11_BUFFER_DESC ibDesc{};
            ibDesc.ByteWidth = static_cast<UINT>(mesh.cpuMesh.indices.size() * sizeof(std::uint32_t));
            ibDesc.Usage = D3D11_USAGE_IMMUTABLE;
            ibDesc.BindFlags = D3D11_BIND_INDEX_BUFFER;
            D3D11_SUBRESOURCE_DATA ibData{};
            ibData.pSysMem = mesh.cpuMesh.indices.data();
            if (FAILED(device->CreateBuffer(&ibDesc, &ibData, mesh.indexBuffer.GetAddressOf())))
                return Error(error, L"Cannot create 3D mesh index buffer.");
            mesh.indexCount = static_cast<UINT>(mesh.cpuMesh.indices.size());

            if (!mesh.textureAssetId.empty()) {
                if (!LoadCachedImageTexture(
                        mesh.textureAssetId,
                        L"3D mesh texture asset is missing: ",
                        L"3D mesh texture must reference an Image asset: ",
                        mesh.textureView,
                        error))
                    return false;
            }
        }

        // WE-D2: Allocate dynamic vertex buffer & static index buffer for puppet-deformed sprites.
        for (auto& sprite : sprites) {
            sprite.puppetVertexBuffer.Reset();
            sprite.puppetIndexBuffer.Reset();
            sprite.puppetIndexCount = 0;
            if (sprite.puppetConfig.mode == PuppetMotionMode::None) continue;

            std::vector<std::uint32_t> indices;
            BuildPuppetGridIndices(sprite.puppetConfig.gridCols, sprite.puppetConfig.gridRows, &indices);
            const std::size_t vertCount =
                static_cast<std::size_t>(sprite.puppetConfig.gridCols + 1u) *
                static_cast<std::size_t>(sprite.puppetConfig.gridRows + 1u);

            D3D11_BUFFER_DESC vbDesc{};
            vbDesc.ByteWidth = static_cast<UINT>(vertCount * sizeof(PuppetMeshVertex));
            vbDesc.Usage = D3D11_USAGE_DYNAMIC;
            vbDesc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
            vbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            if (FAILED(device->CreateBuffer(&vbDesc, nullptr, sprite.puppetVertexBuffer.GetAddressOf())))
                return Error(error, L"Cannot create 2D puppet dynamic vertex buffer.");

            D3D11_BUFFER_DESC ibDesc{};
            ibDesc.ByteWidth = static_cast<UINT>(indices.size() * sizeof(std::uint32_t));
            ibDesc.Usage = D3D11_USAGE_IMMUTABLE;
            ibDesc.BindFlags = D3D11_BIND_INDEX_BUFFER;
            D3D11_SUBRESOURCE_DATA ibData{};
            ibData.pSysMem = indices.data();
            if (FAILED(device->CreateBuffer(&ibDesc, &ibData, sprite.puppetIndexBuffer.GetAddressOf())))
                return Error(error, L"Cannot create 2D puppet index buffer.");
            sprite.puppetIndexCount = static_cast<UINT>(indices.size());
        }
        return true;
    }

    bool LoadShaderSource(std::wstring_view shaderId, ShaderStage stage, std::string* source,
                          std::string* entry, std::wstring* error) {
        if (!source || !entry) return Error(error, L"Shader source output is null.");
        const auto* shader = FindShader(definition.scene, shaderId);
        if (!shader || shader->stage != stage)
            return Error(error, L"Programmable material references an invalid shader stage.");
        if (!WhaleShaderContract::IsStageSupportedByV1Contract(stage))
            return Error(error, L"Shader stage is not executable by Whale Shader Contract v1.");
        std::wstring entryError;
        if (!WhaleShaderContract::ValidateEntryPoint(shader->entryPoint, &entryError)) return Error(error, entryError);
        const auto* asset = assets.Find(shader->assetId);
        if (!asset || asset->type != AssetType::Shader)
            return Error(error, L"Shader source asset is missing from the package asset database.");
        const auto userSource = ReadTextFile(asset->resolvedPath);
        if (userSource.empty()) return Error(error, L"Shader source file is empty or unreadable.");
        std::wstring safetyError;
        if (!ValidateShaderSourceSafetyBudget(userSource, &safetyError))
            return Error(error, safetyError);
        source->assign(WhaleShaderContract::HlslPreamble());
        source->append("\n");
        source->append(userSource);
        *entry = shader->entryPoint;
        return true;
    }

    bool CreateShaders(std::wstring* error) {
        ComPtr<ID3DBlob> fullscreenVsCode;
        ComPtr<ID3DBlob> copyPsCode;

        const auto fullscreenSource = EngineFullscreenVertexShader();
        if (!CompileShader(fullscreenSource, "WhaleBuiltinFullscreenVertex", "vs_5_0", &fullscreenVsCode, error)) return false;
        if (FAILED(device->CreateVertexShader(
                fullscreenVsCode->GetBufferPointer(), fullscreenVsCode->GetBufferSize(), nullptr,
                fullscreenVertexShader.GetAddressOf())))
            return Error(error, L"Cannot create Whale Scene fullscreen vertex shader.");

        builtinSceneVertexShader.Reset();
        puppetVertexShader.Reset();
        puppetInputLayout.Reset();
        scene3DVertexShader.Reset();
        scene3DPixelShader.Reset();
        scene3DInputLayout.Reset();
        builtinSolidPixelShader.Reset();
        builtinTexturedPixelShader.Reset();
        builtinEffectPixelShader.Reset();

        bool needBuiltinSceneVs = false;
        bool needPuppetVs = false;
        bool needBuiltinSolidPs = false;
        bool needBuiltinTexturedPs = false;
        bool needBuiltinEffectPs = false;

        for (auto& sprite : sprites) {
            if (sprite.puppetConfig.mode != PuppetMotionMode::None) needPuppetVs = true;
            sprite.customVertexShader.Reset();
            sprite.customPixelShader.Reset();
            sprite.vertexUsesQuad = true;

            if (sprite.drawPath == SpriteDrawPath::ProgrammableMaterial) {
                if (!sprite.material)
                    return Error(error, L"Programmable SpriteRenderer is missing its resolved material.");
                if (!sprite.material->vertexShaderId.empty()) {
                    std::string source;
                    std::string entry;
                    ComPtr<ID3DBlob> vsCode;
                    if (!LoadShaderSource(sprite.material->vertexShaderId, ShaderStage::Vertex, &source, &entry, error))
                        return false;
                    if (!CompileShader(source, entry, "vs_5_0", &vsCode, error)) return false;
                    if (FAILED(device->CreateVertexShader(
                            vsCode->GetBufferPointer(), vsCode->GetBufferSize(), nullptr,
                            sprite.customVertexShader.GetAddressOf())))
                        return Error(error, L"Cannot create programmable Whale Scene vertex shader.");
                    sprite.vertexUsesQuad = false;
                } else {
                    needBuiltinSceneVs = true;
                }

                std::string source;
                std::string entry;
                ComPtr<ID3DBlob> psCode;
                if (!LoadShaderSource(sprite.material->pixelShaderId, ShaderStage::Pixel, &source, &entry, error))
                    return false;
                if (!CompileShader(source, entry, "ps_5_0", &psCode, error)) return false;
                if (FAILED(device->CreatePixelShader(
                        psCode->GetBufferPointer(), psCode->GetBufferSize(), nullptr,
                        sprite.customPixelShader.GetAddressOf())))
                    return Error(error, L"Cannot create programmable Whale Scene pixel shader.");
            } else if (sprite.drawPath == SpriteDrawPath::SpriteTexture) {
                needBuiltinSceneVs = true;
                if (sprite.effectKind != SpriteEffectKind::None) needBuiltinEffectPs = true;
                else needBuiltinTexturedPs = true;
            } else {
                needBuiltinSceneVs = true;
                needBuiltinSolidPs = true;
            }
        }

        if (needBuiltinSceneVs) {
            ComPtr<ID3DBlob> sceneVsCode;
            const auto sceneSource = EngineSceneVertexShader();
            if (!CompileShader(sceneSource, "WhaleBuiltinSceneVertex", "vs_5_0", &sceneVsCode, error)) return false;
            if (FAILED(device->CreateVertexShader(
                    sceneVsCode->GetBufferPointer(), sceneVsCode->GetBufferSize(), nullptr,
                    builtinSceneVertexShader.GetAddressOf())))
                return Error(error, L"Cannot create transformed Whale Scene vertex shader.");
        }
        if (needPuppetVs) {
            ComPtr<ID3DBlob> puppetVsCode;
            const auto puppetSource = EnginePuppetVertexShader();
            if (!CompileShader(puppetSource, "WhaleBuiltinPuppetVertex", "vs_5_0", &puppetVsCode, error)) return false;
            if (FAILED(device->CreateVertexShader(
                    puppetVsCode->GetBufferPointer(), puppetVsCode->GetBufferSize(), nullptr,
                    puppetVertexShader.GetAddressOf())))
                return Error(error, L"Cannot create Whale Scene 2D puppet vertex shader.");
            const D3D11_INPUT_ELEMENT_DESC puppetLayout[] = {
                {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0},
            };
            if (FAILED(device->CreateInputLayout(
                    puppetLayout, static_cast<UINT>(std::size(puppetLayout)),
                    puppetVsCode->GetBufferPointer(), puppetVsCode->GetBufferSize(),
                    puppetInputLayout.GetAddressOf())))
                return Error(error, L"Cannot create Whale Scene 2D puppet input layout.");
        }
        if (!meshes3D.empty()) {
            ComPtr<ID3DBlob> vs3dCode;
            const auto vs3dSource = EngineScene3DVertexShader();
            if (!CompileShader(vs3dSource, "WhaleScene3DVertex", "vs_5_0", &vs3dCode, error)) return false;
            if (FAILED(device->CreateVertexShader(
                    vs3dCode->GetBufferPointer(), vs3dCode->GetBufferSize(), nullptr,
                    scene3DVertexShader.GetAddressOf())))
                return Error(error, L"Cannot create Whale Scene 3D vertex shader.");
            const D3D11_INPUT_ELEMENT_DESC meshLayout[] = {
                {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"BLENDINDICES", 0, DXGI_FORMAT_R32G32B32A32_UINT, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"BLENDWEIGHT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 48, D3D11_INPUT_PER_VERTEX_DATA, 0},
            };
            if (FAILED(device->CreateInputLayout(
                    meshLayout, static_cast<UINT>(std::size(meshLayout)),
                    vs3dCode->GetBufferPointer(), vs3dCode->GetBufferSize(),
                    scene3DInputLayout.GetAddressOf())))
                return Error(error, L"Cannot create Whale Scene 3D mesh input layout.");

            ComPtr<ID3DBlob> ps3dCode;
            const auto ps3dSource = EngineScene3DPixelShader();
            if (!CompileShader(ps3dSource, "WhaleScene3DPixel", "ps_5_0", &ps3dCode, error)) return false;
            if (FAILED(device->CreatePixelShader(
                    ps3dCode->GetBufferPointer(), ps3dCode->GetBufferSize(), nullptr,
                    scene3DPixelShader.GetAddressOf())))
                return Error(error, L"Cannot create Whale Scene 3D pixel shader.");
        }
        if (needBuiltinTexturedPs) {
            ComPtr<ID3DBlob> texturedPsCode;
            const auto source = EngineTexturedPixelShader();
            if (!CompileShader(source, "WhaleBuiltinTextured", "ps_5_0", &texturedPsCode, error)) return false;
            if (FAILED(device->CreatePixelShader(
                    texturedPsCode->GetBufferPointer(), texturedPsCode->GetBufferSize(), nullptr,
                    builtinTexturedPixelShader.GetAddressOf())))
                return Error(error, L"Cannot create Whale Scene textured pixel shader.");
        }
        if (needBuiltinEffectPs) {
            ComPtr<ID3DBlob> effectPsCode;
            const auto source = EngineEffectPixelShader();
            if (!CompileShader(source, "WhaleBuiltinEffect", "ps_5_0", &effectPsCode, error)) return false;
            if (FAILED(device->CreatePixelShader(
                    effectPsCode->GetBufferPointer(), effectPsCode->GetBufferSize(), nullptr,
                    builtinEffectPixelShader.GetAddressOf())))
                return Error(error, L"Cannot create Whale Scene 2.5D effect pixel shader.");
        }
        if (needBuiltinSolidPs) {
            ComPtr<ID3DBlob> solidPsCode;
            const auto source = EngineSolidPixelShader();
            if (!CompileShader(source, "WhaleBuiltinSolid", "ps_5_0", &solidPsCode, error)) return false;
            if (FAILED(device->CreatePixelShader(
                    solidPsCode->GetBufferPointer(), solidPsCode->GetBufferSize(), nullptr,
                    builtinSolidPixelShader.GetAddressOf())))
                return Error(error, L"Cannot create Whale Scene solid pixel shader.");
        }

        const auto copySource = EngineCopyPixelShader();
        if (!CompileShader(copySource, "WhaleBuiltinCopy", "ps_5_0", &copyPsCode, error)) return false;
        if (FAILED(device->CreatePixelShader(
                copyPsCode->GetBufferPointer(), copyPsCode->GetBufferSize(), nullptr,
                copyPixelShader.GetAddressOf())))
            return Error(error, L"Cannot create Whale Scene copy pixel shader.");

        for (auto& shader : postProcessShaders) shader.Reset();
        for (const auto& pass : postProcessPlan.postProcessPasses) {
            const auto shaderIndex = PostProcessShaderIndex(pass.effect.effect);
            if (shaderIndex >= postProcessShaders.size())
                return Error(error, L"Post-process effect index is outside the D3D11 shader cache.");
            if (postProcessShaders[shaderIndex]) continue;

            ComPtr<ID3DBlob> effectCode;
            const auto effectSource = WhalePostProcessShaderLibrary::PixelShaderSource(pass.effect.effect);
            if (!CompileShader(
                    effectSource,
                    WhalePostProcessShaderLibrary::kEntryPoint,
                    "ps_5_0",
                    &effectCode,
                    error)) return false;
            if (FAILED(device->CreatePixelShader(
                    effectCode->GetBufferPointer(), effectCode->GetBufferSize(), nullptr,
                    postProcessShaders[shaderIndex].GetAddressOf())))
                return Error(error, L"Cannot create Whale Scene post-process pixel shader.");
        }
        return true;
    }

    bool Load(const fs::path& packageRoot, HWND nextWindow, std::wstring* error) {
        Reset();
        if (!nextWindow || !IsWindow(nextWindow)) return Error(error, L"Whale Scene D3D11 window is invalid.");
        window = nextWindow;

        if (!WhaleContentPackage::Load(packageRoot, &package, &lastError)) return Error(error, lastError);
        if (package.manifest.kind != ContentKind::Wallpaper || package.manifest.runtime != ContentRuntimeKind::Scene)
            return Error(error, L"Whale Scene D3D11 renderer requires a wallpaper scene package.");
        if (!WhaleContentDefinitionLoader::FromPackage(package, &contentDefinition, &lastError))
            return Error(error, lastError);
        if (!WhaleSceneSerializer::DeserializePackage(package, &definition, &lastError)) return Error(error, lastError);
        // WE-D1: D3D11 executes spatial:3d scenes (mesh assets/primitives, camera,
        // depth buffer, up to 12 lights, and Linear/Exponential fog), while D2D continues
        // to refuse spatial:3d explicitly.
        if (!WhaleParticleSerializer::DeserializeEmitters(package.entrySourceUtf8, &definition, &lastError))
            return Error(error, lastError);
        if (!assets.Build(package.root, definition, &lastError)) return Error(error, lastError);
        bool hasFontAssets = false;
        for (const auto& asset : definition.scene.assets) {
            if (asset.type == AssetType::Font) {
                hasFontAssets = true;
                break;
            }
        }
        if (hasFontAssets) {
            if (!textDWrite &&
                FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                           reinterpret_cast<IUnknown**>(textDWrite.GetAddressOf()))))
                return Error(error, L"Cannot create DirectWrite factory for Whale Scene font assets.");
            if (!packageFonts.Build(textDWrite.Get(), definition.scene, assets, &lastError))
                return Error(error, lastError);
        }
        if (!runtime.Initialize(definition, &lastError)) return Error(error, lastError);
        if (!particleRuntime.Initialize(definition, &lastError)) return Error(error, lastError);
        if (!ResolveSceneSprites(error)) return false;
        if (!ResolveSceneMeshes3D(error)) return false;
        if (!BuildRenderGraph(error)) return false;
        if (!CreateDeviceAndSwapChain(error)) return false;
        if (!CreateStates(error)) return false;
        if (!CreateTextures(error)) return false;
        if (!CreateShaders(error)) return false;

        if (!definition.particleEmitters.empty()) {
            std::uint64_t requestedCapacity = 0;
            for (const auto& emitter : definition.particleEmitters)
                requestedCapacity += ParticleGpuInstanceCapacity(emitter);
            if (requestedCapacity == 0 ||
                requestedCapacity > WhaleD3D11ParticleRenderer::kMaxGpuInstances)
                return Error(error, L"Particle GPU instance requirement exceeds the renderer budget.");
            if (!particleRenderer.Initialize(
                    device.Get(), static_cast<std::uint32_t>(requestedCapacity), &lastError))
                return Error(error, lastError);
        }

        loaded = true;
        lastError.clear();
        if (error) error->clear();
        return true;
    }

    template <typename T>
    bool Upload(ID3D11Buffer* buffer, const T& value, std::wstring* error) {
        if (!buffer) return Error(error, L"Whale Scene constant buffer is unavailable.");
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context->Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
            return Error(error, L"Cannot update Whale Scene constant buffer.");
        *static_cast<T*>(mapped.pData) = value;
        context->Unmap(buffer, 0);
        return true;
    }

    ObjectConstants BuildSpriteObjectConstants(
        const PreparedSprite& sprite,
        SpriteBlendMode blendMode,
        SpriteMaskChannel maskChannel) const noexcept {
        ObjectConstants object{};
        BuildNodeWorld(definition.scene, *sprite.node, runtime, width, height, object.world);
        object.size[0] = static_cast<float>(width);
        object.size[1] = static_cast<float>(height);
        Color4 color{1.0, 1.0, 1.0, 1.0};
        if (const auto* tint = runtime.GetProperty(PropertyAddress{sprite.component->id, L"tint"}))
            color = ReadColor(tint, color);
        if (sprite.drawPath != SpriteDrawPath::ProgrammableMaterial) {
            if (const auto* property = sprite.material ? FindMaterialProperty(*sprite.material, L"color") : nullptr) {
                const auto materialColor = ReadColor(&property->defaultValue, Color4{1.0, 1.0, 1.0, 1.0});
                color.r *= materialColor.r;
                color.g *= materialColor.g;
                color.b *= materialColor.b;
                color.a *= materialColor.a;
            }
        }
        object.color[0] = static_cast<float>(color.r);
        object.color[1] = static_cast<float>(color.g);
        object.color[2] = static_cast<float>(color.b);
        object.color[3] = static_cast<float>(color.a);
        object.opacity = static_cast<float>(std::clamp(
            ReadFloat(runtime.GetProperty(PropertyAddress{sprite.component->id, L"opacity"}), 1.0) *
                ResolveNodeOpacity(definition.scene, *sprite.node, runtime),
            0.0,
            1.0));
        object.objectFlags = PackSpriteObjectFlags(
            SpriteBlendModeRequiresPremultipliedRgb(blendMode),
            !sprite.maskTextureAssetId.empty(),
            maskChannel);
        return object;
    }

    SpriteEffectConstants BuildSpriteEffectConstants(
        const PreparedSprite& sprite,
        const FrameConstants& frame) const noexcept {
        SpriteEffectConstants out{};
        out.kind = static_cast<std::uint32_t>(sprite.effectKind);
        out.hasMask = sprite.maskTextureAssetId.empty() ? 0.0f : 1.0f;

        auto readProp = [&](std::wstring_view name) -> const PropertyValue* {
            if (const auto* live = runtime.GetProperty(PropertyAddress{sprite.component->id, std::wstring(name)}))
                return live;
            if (const auto* declared = FindComponentProperty(*sprite.component, name))
                return &declared->defaultValue;
            return nullptr;
        };

        out.strength = static_cast<float>(ClampSpriteEffectStrength(
            ReadFloat(readProp(L"effectStrength"), DefaultSpriteEffectStrength(sprite.effectKind))));
        out.speed = static_cast<float>(ClampSpriteEffectSpeed(
            ReadFloat(readProp(L"effectSpeed"), DefaultSpriteEffectSpeed(sprite.effectKind))));
        out.frequency = static_cast<float>(ClampSpriteEffectFrequency(
            ReadFloat(readProp(L"effectFrequency"), DefaultSpriteEffectFrequency(sprite.effectKind))));
        out.focus = static_cast<float>(ClampSpriteEffectFocus(
            ReadFloat(readProp(L"effectFocus"), 0.5)));

        if (sprite.effectKind == SpriteEffectKind::DepthParallax) {
            double px = frame.resolution[0] > 0.0f
                ? static_cast<double>(frame.mousePosition[0]) / static_cast<double>(frame.resolution[0])
                : 0.5;
            double py = frame.resolution[1] > 0.0f
                ? static_cast<double>(frame.mousePosition[1]) / static_cast<double>(frame.resolution[1])
                : 0.5;
            if (WhaleSceneRuntimeModel::FindInput(definition, inputbus::kPointerX))
                px = ReadFloat(runtime.GetInput(inputbus::kPointerX), 0.5);
            if (WhaleSceneRuntimeModel::FindInput(definition, inputbus::kPointerY))
                py = ReadFloat(runtime.GetInput(inputbus::kPointerY), 0.5);
            out.param0 = static_cast<float>(std::clamp((px - 0.5) * 2.0, -1.0, 1.0));
            out.param1 = static_cast<float>(std::clamp((py - 0.5) * 2.0, -1.0, 1.0));
        } else if (sprite.effectKind == SpriteEffectKind::WaterFlow) {
            const Vec2 dir = ReadVec2(readProp(L"effectDirection"), Vec2{1.0, 0.0});
            out.param0 = static_cast<float>(dir.x);
            out.param1 = static_cast<float>(dir.y);
        } else if (sprite.effectKind == SpriteEffectKind::Ripple) {
            const Vec2 center = ReadVec2(readProp(L"effectCenter"), Vec2{0.5, 0.5});
            out.param0 = static_cast<float>(std::clamp(center.x, 0.0, 1.0));
            out.param1 = static_cast<float>(std::clamp(center.y, 0.0, 1.0));
        }
        return out;
    }

    const Vec4* FindNodeClipRect(const SceneNodeDefinition& node) const noexcept {
        const auto* transform = FindTransform(node);
        if (!transform) return nullptr;
        const PropertyValue* live = runtime.GetProperty(PropertyAddress{transform->id, L"clipRect"});
        if (const auto* clipValue = live ? std::get_if<Vec4>(live) : nullptr) return clipValue;
        for (const auto& property : transform->properties) {
            if (property.name == L"clipRect" && property.type == PropertyType::Vec4) {
                return std::get_if<Vec4>(&property.defaultValue);
            }
        }
        return nullptr;
    }

    bool ExecuteScene3DMeshPass(
        WhaleD3D11RenderTarget* sceneColor,
        const FrameConstants& frame,
        std::wstring* error) {
        if (meshes3D.empty() || !scene3DVertexShader || !scene3DPixelShader || !scene3DInputLayout || !depthStencilView)
            return true;

        ID3D11RenderTargetView* target = sceneColor->RenderTargetView();
        context->OMSetRenderTargets(1, &target, depthStencilView.Get());
        context->ClearDepthStencilView(depthStencilView.Get(), D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
        context->OMSetDepthStencilState(depthStencilState3D.Get(), 0);
        context->RSSetState(rasterizerState3D.Get());
        context->OMSetBlendState(blendStates[SpriteBlendModeIndex(SpriteBlendMode::Normal)].Get(), nullptr, 0xFFFFFFFFu);

        Vec3 eye{0.0, 0.9, -3.2};
        Vec3 lookTarget{0.0, 0.0, 0.0};
        double fov = 50.0;
        double nearZ = 0.1;
        double farZ = 100.0;
        bool ortho = false;
        if (const auto* root = WhaleSceneModel::FindNode(definition.scene, definition.scene.rootNodeId)) {
            if (const auto* tf = FindTransform(*root)) {
                eye = ReadVec3(runtime.GetProperty(PropertyAddress{tf->id, L"cameraPosition"}), eye);
                lookTarget = ReadVec3(runtime.GetProperty(PropertyAddress{tf->id, L"cameraTarget"}), lookTarget);
                fov = ReadFloat(runtime.GetProperty(PropertyAddress{tf->id, L"cameraFov"}), fov);
                nearZ = ReadFloat(runtime.GetProperty(PropertyAddress{tf->id, L"cameraNear"}), nearZ);
                farZ = ReadFloat(runtime.GetProperty(PropertyAddress{tf->id, L"cameraFar"}), farZ);
                ortho = ReadBool(runtime.GetProperty(PropertyAddress{tf->id, L"cameraOrtho"}), false);
            }
        }

        const float aspect = static_cast<float>(sceneColor->Width()) / static_cast<float>(std::max(1u, sceneColor->Height()));
        const Float3 eyeF{static_cast<float>(eye.x), static_cast<float>(eye.y), static_cast<float>(eye.z)};
        const Float3 targetF{static_cast<float>(lookTarget.x), static_cast<float>(lookTarget.y), static_cast<float>(lookTarget.z)};
        const Mat4RowMajor view = Mat4LookAtLH(eyeF, targetF);
        const Mat4RowMajor proj = ortho
            ? Mat4OrthographicLH(4.0f * aspect, 4.0f, static_cast<float>(nearZ), static_cast<float>(farZ))
            : Mat4PerspectiveFovLH(static_cast<float>(fov), aspect, static_cast<float>(nearZ), static_cast<float>(farZ));
        const Mat4RowMajor vp = Mat4Multiply(view, proj);

        GpuScene3DConstants sceneCb{};
        std::copy(std::begin(vp.m), std::end(vp.m), std::begin(sceneCb.viewProj));
        sceneCb.cameraPosAndAmbient[0] = eyeF.x;
        sceneCb.cameraPosAndAmbient[1] = eyeF.y;
        sceneCb.cameraPosAndAmbient[2] = eyeF.z;
        sceneCb.cameraPosAndAmbient[3] = 0.22f;

        if (!definition.fog.empty()) {
            const auto& fog = definition.fog.front();
            sceneCb.fogColorAndEnabled[0] = static_cast<float>(std::clamp(fog.color.r, 0.0, 1.0));
            sceneCb.fogColorAndEnabled[1] = static_cast<float>(std::clamp(fog.color.g, 0.0, 1.0));
            sceneCb.fogColorAndEnabled[2] = static_cast<float>(std::clamp(fog.color.b, 0.0, 1.0));
            sceneCb.fogColorAndEnabled[3] = 1.0f;
            sceneCb.fogParams[0] = (fog.mode == FogMode::Exponential) ? 1.0f : 0.0f;
            sceneCb.fogParams[1] = static_cast<float>(fog.startOrDensity);
            sceneCb.fogParams[2] = static_cast<float>(fog.end);
            if (sprites.empty()) {
                const float fogClear[4]{sceneCb.fogColorAndEnabled[0], sceneCb.fogColorAndEnabled[1],
                                        sceneCb.fogColorAndEnabled[2], 1.0f};
                context->ClearRenderTargetView(target, fogClear);
            }
        }

        const std::size_t lightCount = std::min<std::size_t>(definition.lights.size(), kMaxLightsPerScene);
        sceneCb.fogParams[3] = static_cast<float>(lightCount);
        for (std::size_t i = 0; i < lightCount; ++i) {
            const auto& light = definition.lights[i];
            Vec3 pos{0.0, 2.5, -2.5};
            Vec3 dir{0.35, -0.75, 0.55};
            if (const auto* ln = WhaleSceneModel::FindNode(definition.scene, light.nodeId)) {
                if (const auto* tf = FindTransform(*ln)) {
                    pos = ReadVec3(runtime.GetProperty(PropertyAddress{tf->id, L"position3D"}), pos);
                    dir = ReadVec3(runtime.GetProperty(PropertyAddress{tf->id, L"direction3D"}), dir);
                }
            }
            const Float3 nDir = Float3Normalize({static_cast<float>(dir.x), static_cast<float>(dir.y), static_cast<float>(dir.z)},
                                                {0.0f, -1.0f, 0.0f});
            auto& dst = sceneCb.lights[i];
            dst.posAndType[0] = static_cast<float>(pos.x);
            dst.posAndType[1] = static_cast<float>(pos.y);
            dst.posAndType[2] = static_cast<float>(pos.z);
            dst.posAndType[3] = static_cast<float>(static_cast<int>(light.type));
            dst.dirAndRange[0] = nDir.x;
            dst.dirAndRange[1] = nDir.y;
            dst.dirAndRange[2] = nDir.z;
            dst.dirAndRange[3] = static_cast<float>(std::max(0.0, light.range));
            dst.colorAndIntensity[0] = static_cast<float>(std::clamp(light.color.r, 0.0, 1.0));
            dst.colorAndIntensity[1] = static_cast<float>(std::clamp(light.color.g, 0.0, 1.0));
            dst.colorAndIntensity[2] = static_cast<float>(std::clamp(light.color.b, 0.0, 1.0));
            dst.colorAndIntensity[3] = static_cast<float>(std::max(0.0, light.intensity));
            dst.spotParams[0] = static_cast<float>(light.spotInnerCos);
            dst.spotParams[1] = static_cast<float>(light.spotOuterCos);
        }
        if (lightCount == 0) {
            sceneCb.fogParams[3] = 1.0f;
            sceneCb.lights[0].posAndType[3] = 3.0f; // Directional
            sceneCb.lights[0].dirAndRange[0] = 0.35f;
            sceneCb.lights[0].dirAndRange[1] = -0.75f;
            sceneCb.lights[0].dirAndRange[2] = 0.55f;
            sceneCb.lights[0].colorAndIntensity[0] = 1.0f;
            sceneCb.lights[0].colorAndIntensity[1] = 0.98f;
            sceneCb.lights[0].colorAndIntensity[2] = 0.95f;
            sceneCb.lights[0].colorAndIntensity[3] = 1.0f;
        }

        if (!Upload(scene3DBuffer.Get(), sceneCb, error)) return false;

        context->IASetInputLayout(scene3DInputLayout.Get());
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(scene3DVertexShader.Get(), nullptr, 0);
        context->PSSetShader(scene3DPixelShader.Get(), nullptr, 0);
        ID3D11Buffer* vsCbs[3]{scene3DBuffer.Get(), meshObject3DBuffer.Get(), meshSkin3DBuffer.Get()};
        ID3D11Buffer* psCbs[2]{scene3DBuffer.Get(), meshObject3DBuffer.Get()};
        context->VSSetConstantBuffers(0, 3, vsCbs);
        context->PSSetConstantBuffers(0, 2, psCbs);
        ID3D11SamplerState* sampler = linearSampler.Get();
        context->PSSetSamplers(0, 1, &sampler);

        bool skinDisabledUploaded = false;
        for (const auto& mesh : meshes3D) {
            if (!mesh.vertexBuffer || !mesh.indexBuffer || mesh.indexCount == 0) continue;
            Vec3 pos{0.0, 0.0, 0.0};
            Vec3 rot{0.0, mesh.cpuMesh.HasSkin() ? 0.0 : static_cast<double>(frame.time) * 25.0, 0.0};
            Vec3 scale{1.0, 1.0, 1.0};
            double opacity = 1.0;
            if (mesh.node) {
                if (const auto* tf = FindTransform(*mesh.node)) {
                    pos = ReadVec3(runtime.GetProperty(PropertyAddress{tf->id, L"position3D"}), pos);
                    rot = ReadVec3(runtime.GetProperty(PropertyAddress{tf->id, L"rotation3D"}), rot);
                    scale = ReadVec3(runtime.GetProperty(PropertyAddress{tf->id, L"scale3D"}), scale);
                    opacity = ReadFloat(runtime.GetProperty(PropertyAddress{tf->id, L"opacity"}), 1.0);
                }
            }
            const Mat4RowMajor world = Mat4TRS(
                {static_cast<float>(pos.x), static_cast<float>(pos.y), static_cast<float>(pos.z)},
                {static_cast<float>(rot.x), static_cast<float>(rot.y), static_cast<float>(rot.z)},
                {static_cast<float>(scale.x), static_cast<float>(scale.y), static_cast<float>(scale.z)});

            GpuMeshObject3DConstants objCb{};
            std::copy(std::begin(world.m), std::end(world.m), std::begin(objCb.world));
            objCb.baseColor[0] = static_cast<float>(mesh.baseColor.r);
            objCb.baseColor[1] = static_cast<float>(mesh.baseColor.g);
            objCb.baseColor[2] = static_cast<float>(mesh.baseColor.b);
            objCb.baseColor[3] = static_cast<float>(mesh.baseColor.a);
            objCb.materialParams[0] = mesh.roughness;
            objCb.materialParams[1] = mesh.metallic;
            objCb.materialParams[2] = mesh.textureView ? 1.0f : 0.0f;
            objCb.materialParams[3] = static_cast<float>(std::clamp(opacity, 0.0, 1.0));
            if (!Upload(meshObject3DBuffer.Get(), objCb, error)) return false;

            if (mesh.cpuMesh.HasSkin()) {
                const int clipIndex = !mesh.animationClipName.empty()
                    ? FindGlbAnimationClipIndex(mesh.cpuMesh.skeleton, mesh.animationClipName)
                    : mesh.animationClipIndex;
                EvaluateGlbSkinMatrices(
                    mesh.cpuMesh.skeleton,
                    frame.time * mesh.animationSpeed,
                    clipIndex,
                    mesh.animationLoop,
                    &skinPaletteScratch);
                const std::size_t boneCount = std::min(skinPaletteScratch.size(), kMaxSkinBones3D);
                for (std::size_t bi = 0; bi < boneCount; ++bi) {
                    std::memcpy(meshSkin3DScratch.bones[bi], skinPaletteScratch[bi].m, sizeof(skinPaletteScratch[bi].m));
                }
                meshSkin3DScratch.skinParams[0] = boneCount > 0u ? 1u : 0u;
                meshSkin3DScratch.skinParams[1] = static_cast<std::uint32_t>(boneCount);
                meshSkin3DScratch.skinParams[2] = 0u;
                meshSkin3DScratch.skinParams[3] = 0u;
                if (!Upload(meshSkin3DBuffer.Get(), meshSkin3DScratch, error)) return false;
                skinDisabledUploaded = false;
            } else if (!skinDisabledUploaded) {
                meshSkin3DScratch.skinParams[0] = 0u;
                meshSkin3DScratch.skinParams[1] = 0u;
                meshSkin3DScratch.skinParams[2] = 0u;
                meshSkin3DScratch.skinParams[3] = 0u;
                if (!Upload(meshSkin3DBuffer.Get(), meshSkin3DScratch, error)) return false;
                skinDisabledUploaded = true;
            }

            ID3D11ShaderResourceView* tex = mesh.textureView.Get();
            context->PSSetShaderResources(0, 1, &tex);

            const UINT stride = sizeof(MeshVertex3D);
            const UINT offset = 0;
            ID3D11Buffer* vb = mesh.vertexBuffer.Get();
            context->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
            context->IASetIndexBuffer(mesh.indexBuffer.Get(), DXGI_FORMAT_R32_UINT, 0);
            context->DrawIndexed(mesh.indexCount, 0, 0);
        }

        context->OMSetDepthStencilState(nullptr, 0);
        context->RSSetState(nullptr);
        context->IASetInputLayout(nullptr);
        context->OMSetRenderTargets(1, &target, nullptr);
        return true;
    }

    bool ExecuteScenePass(
        const FrameConstants& frame,
        const WhaleGpuParameterBlock& parameters,
        std::wstring* error) {
        if (sprites.empty() && meshes3D.empty()) return Error(error, L"Whale Scene D3D11 sprite list is empty.");
        auto* sceneColor = renderTargets.Find(kSceneColorResource);
        if (!sceneColor || !sceneColor->Valid()) return Error(error, L"SceneColor render target is unavailable.");

        UnbindShaderResources();
        ID3D11RenderTargetView* target = sceneColor->RenderTargetView();
        context->OMSetRenderTargets(1, &target, nullptr);
        const float clear[4]{0.0f, 0.0f, 0.0f, 1.0f};
        context->ClearRenderTargetView(target, clear);
        SetViewport(sceneColor->Width(), sceneColor->Height());

        if (definition.scene.spatial == SceneSpatialMode::ThreeD && !meshes3D.empty()) {
            if (!ExecuteScene3DMeshPass(sceneColor, frame, error)) return false;
        }
        if (sprites.empty()) return true;

        if (!Upload(frameBuffer.Get(), frame, error)) return false;
        if (!Upload(parameterBuffer.Get(), parameters, error)) return false;

        context->IASetInputLayout(nullptr);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

        ID3D11Buffer* frameCb = frameBuffer.Get();
        ID3D11Buffer* objectCb = objectBuffer.Get();
        ID3D11Buffer* parameterCb = parameterBuffer.Get();
        context->VSSetConstantBuffers(WhaleShaderContract::kFrameCBufferRegister, 1, &frameCb);
        context->VSSetConstantBuffers(WhaleShaderContract::kObjectCBufferRegister, 1, &objectCb);
        context->VSSetConstantBuffers(WhaleShaderContract::kParameterCBufferRegister, 1, &parameterCb);
        context->PSSetConstantBuffers(WhaleShaderContract::kFrameCBufferRegister, 1, &frameCb);
        context->PSSetConstantBuffers(WhaleShaderContract::kObjectCBufferRegister, 1, &objectCb);
        context->PSSetConstantBuffers(WhaleShaderContract::kParameterCBufferRegister, 1, &parameterCb);

        ID3D11SamplerState* sampler = linearSampler.Get();
        context->PSSetSamplers(WhaleShaderContract::kLinearSamplerRegister, 1, &sampler);
        const float blendFactor[4]{};

        for (auto& sprite : sprites) {
            if (!sprite.node || !sprite.component) continue;
            if (sprite.videoTexture && sprite.videoTexture->Valid()) {
                std::wstring videoError;
                if (!sprite.videoTexture->Update(
                        context.Get(), static_cast<double>(frame.time),
                        sprite.videoLoop, sprite.videoPlaybackRate, &videoError)) {
                    context->RSSetState(nullptr);
                    return Error(error, videoError);
                }
            }
            SpriteBlendMode blendMode = sprite.blendMode;
            if (!ResolveSpriteBlendModeValue(*sprite.component, &blendMode, error)) {
                context->RSSetState(nullptr);
                return false;
            }
            SpriteMaskChannel maskChannel = sprite.maskChannel;
            if (!ResolveSpriteMaskChannelValue(*sprite.component, &maskChannel, error)) {
                context->RSSetState(nullptr);
                return false;
            }
            const ObjectConstants object = BuildSpriteObjectConstants(sprite, blendMode, maskChannel);
            if (sprite.drawPath != SpriteDrawPath::ProgrammableMaterial && object.opacity <= 0.0f) continue;

            if (const Vec4* clipValue = FindNodeClipRect(*sprite.node)) {
                const NodeTransformState transformState = ReadTransformState(*sprite.node, runtime);
                ClipRectQuery query;
                query.rect = ClipRectFromVec4(*clipValue);
                query.position = transformState.position;
                query.scale = transformState.scale;
                query.canvasWidth = static_cast<double>(sceneColor->Width());
                query.canvasHeight = static_cast<double>(sceneColor->Height());
                ClipRectIntersection hit;
                ScissorRectPixels scissor;
                if (!ResolveClipRect(query, &hit) ||
                    !QuantizeClipRectToPixels(hit, sceneColor->Width(), sceneColor->Height(), &scissor)) {
                    continue;
                }
                const D3D11_RECT rect{scissor.left, scissor.top, scissor.right, scissor.bottom};
                context->RSSetState(scissorRasterizerState.Get());
                context->RSSetScissorRects(1, &rect);
            } else {
                context->RSSetState(nullptr);
            }

            if (!Upload(objectBuffer.Get(), object, error)) {
                context->RSSetState(nullptr);
                return false;
            }

            ID3D11BlendState* blendState = blendStates[SpriteBlendModeIndex(blendMode)].Get();
            if (!blendState) {
                context->RSSetState(nullptr);
                return Error(error, L"Whale Scene D3D11 blend state is unavailable.");
            }
            context->OMSetBlendState(blendState, blendFactor, 0xFFFFFFFFu);

            const bool usePuppet =
                sprite.puppetConfig.mode != PuppetMotionMode::None &&
                sprite.puppetVertexBuffer && sprite.puppetIndexBuffer && sprite.puppetIndexCount > 0 &&
                puppetVertexShader && puppetInputLayout && !sprite.customVertexShader;

            ID3D11VertexShader* vs = usePuppet
                ? puppetVertexShader.Get()
                : ((sprite.customVertexShader && !shaderGuard.IsIsolated())
                       ? sprite.customVertexShader.Get()
                       : builtinSceneVertexShader.Get());
            ID3D11PixelShader* ps = nullptr;
            if (sprite.drawPath == SpriteDrawPath::ProgrammableMaterial && !shaderGuard.IsIsolated()) {
                ps = sprite.customPixelShader.Get();
            } else if (sprite.drawPath == SpriteDrawPath::SpriteTexture ||
                       (sprite.drawPath == SpriteDrawPath::ProgrammableMaterial && sprite.textureViews[0])) {
                if (sprite.effectKind != SpriteEffectKind::None) {
                    const SpriteEffectConstants effectConstants = BuildSpriteEffectConstants(sprite, frame);
                    if (!Upload(effectBuffer.Get(), effectConstants, error)) {
                        context->RSSetState(nullptr);
                        return false;
                    }
                    ID3D11Buffer* effectCb = effectBuffer.Get();
                    context->PSSetConstantBuffers(4, 1, &effectCb);
                    ps = builtinEffectPixelShader.Get();
                } else {
                    ps = builtinTexturedPixelShader.Get();
                }
            } else {
                ps = builtinSolidPixelShader.Get();
            }
            if (!vs || !ps) {
                context->RSSetState(nullptr);
                return Error(error, L"Whale Scene D3D11 sprite shader is unavailable for " + sprite.component->id);
            }

            context->VSSetShader(vs, nullptr, 0);
            context->PSSetShader(ps, nullptr, 0);

            ID3D11ShaderResourceView* standardTextures[2]{
                sprite.textureViews[0].Get(),
                sprite.textureViews[1].Get(),
            };
            context->PSSetShaderResources(0, 2, standardTextures);
            ID3D11ShaderResourceView* userTextures[8]{};
            for (std::size_t i = 0; i < 8; ++i) userTextures[i] = sprite.textureViews[8 + i].Get();
            context->PSSetShaderResources(WhaleShaderContract::kFirstUserTextureRegister, 8, userTextures);

            if (usePuppet) {
                sprite.puppetSpring.Step(
                    frame.deltaTime,
                    frame.mouseVelocity[0] * 0.002f,
                    frame.mouseVelocity[1] * 0.002f,
                    sprite.puppetConfig);
                EvaluatePuppetMeshVertices(sprite.puppetConfig, frame.time, sprite.puppetSpring, &sprite.puppetVertices);
                D3D11_MAPPED_SUBRESOURCE mapped{};
                if (SUCCEEDED(context->Map(sprite.puppetVertexBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                    std::memcpy(mapped.pData, sprite.puppetVertices.data(),
                                sprite.puppetVertices.size() * sizeof(PuppetMeshVertex));
                    context->Unmap(sprite.puppetVertexBuffer.Get(), 0);
                }
                const UINT stride = sizeof(PuppetMeshVertex);
                const UINT offset = 0;
                ID3D11Buffer* vb = sprite.puppetVertexBuffer.Get();
                context->IASetInputLayout(puppetInputLayout.Get());
                context->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
                context->IASetIndexBuffer(sprite.puppetIndexBuffer.Get(), DXGI_FORMAT_R32_UINT, 0);
                context->DrawIndexed(sprite.puppetIndexCount, 0, 0);
                context->IASetInputLayout(nullptr);
            } else {
                context->Draw(sprite.vertexUsesQuad ? 6u : 3u, 0);
            }
        }
        context->RSSetState(nullptr);
        return true;
    }

    bool ExecuteParticlePass(
        const RenderPassDefinition& pass,
        double timeSeconds,
        std::wstring* error) {
        if (pass.reads.size() != 1 || pass.writes.size() != 1)
            return Error(error, L"Whale Scene particle pass requires exactly one input and one output color resource.");
        if (!particleRenderer.Initialized())
            return Error(error, L"Whale Scene particle pass is present but the D3D11 particle renderer is not initialized.");

        auto* input = renderTargets.Find(pass.reads.front());
        auto* output = renderTargets.Find(pass.writes.front());
        if (!input || !input->Valid() || !output || !output->Valid())
            return Error(error, L"Whale Scene particle pass resources are unavailable.");

        // Keep the field formula in one platform-independent place. D3D11 only turns
        // the returned samples into GPU instances; it does not know the hash, pulse,
        // comet arch, petal drift, or any other legacy formula.
        std::vector<AnalyticParticleSample> analyticSamples;
        for (const auto& emitter : definition.particleEmitters) {
            if (!IsAnalyticEmitterMode(emitter.mode)) continue;
            auto samples = EvaluateAnalyticParticleField(
                emitter,
                static_cast<double>(output->Width()),
                static_cast<double>(output->Height()),
                timeSeconds);
            analyticSamples.insert(
                analyticSamples.end(),
                std::make_move_iterator(samples.begin()),
                std::make_move_iterator(samples.end()));
        }

        UnbindShaderResources();
        context->OMSetRenderTargets(0, nullptr, nullptr);
        std::wstring particleError;
        const std::span<const AnalyticParticleSample> analyticSpan(
            analyticSamples.data(), analyticSamples.size());
        std::vector<ID3D11ShaderResourceView*> rawEmitterTextures;
        rawEmitterTextures.reserve(emitterTextures.size());
        for (const auto& tex : emitterTextures) rawEmitterTextures.push_back(tex.Get());
        const std::span<ID3D11ShaderResourceView* const> emitterTextureSpan(
            rawEmitterTextures.data(), rawEmitterTextures.size());
        if (!particleRenderer.Draw(
                context.Get(), output->RenderTargetView(), input->ShaderResourceView(),
                output->Width(), output->Height(), particleRuntime, analyticSpan, &particleError,
                emitterTextureSpan))
            return Error(error, particleError.empty() ? L"Whale Scene particle pass failed." : particleError);
        return true;
    }

    bool ExecutePostProcessPass(
        const PostProcessPassPlan& pass,
        float timeSeconds,
        std::wstring* error) {
        auto* input = renderTargets.Find(pass.inputResourceId);
        auto* output = renderTargets.Find(pass.outputResourceId);
        WhaleD3D11RenderTarget* auxiliary = nullptr;
        if (!pass.auxiliaryInputResourceId.empty())
            auxiliary = renderTargets.Find(pass.auxiliaryInputResourceId);
        if (!input || !input->Valid() || !output || !output->Valid() ||
            (!pass.auxiliaryInputResourceId.empty() && (!auxiliary || !auxiliary->Valid())))
            return Error(error, L"Whale Scene post-process resources are unavailable for " + pass.effect.id + L".");

        const auto shaderIndex = PostProcessShaderIndex(pass.effect.effect);
        if (shaderIndex >= postProcessShaders.size() || !postProcessShaders[shaderIndex])
            return Error(error, L"Whale Scene post-process shader is unavailable for " + pass.effect.id + L".");

        const auto constants = WhalePostProcessShaderLibrary::MakeConstants(
            pass.effect, input->Width(), input->Height(), timeSeconds);
        if (!Upload(postProcessBuffer.Get(), constants, error)) return false;

        UnbindShaderResources();
        context->OMSetRenderTargets(0, nullptr, nullptr);
        ID3D11RenderTargetView* target = output->RenderTargetView();
        context->OMSetRenderTargets(1, &target, nullptr);
        const float clear[4]{0.0f, 0.0f, 0.0f, 1.0f};
        context->ClearRenderTargetView(target, clear);
        SetViewport(output->Width(), output->Height());

        context->IASetInputLayout(nullptr);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(fullscreenVertexShader.Get(), nullptr, 0);
        context->PSSetShader(postProcessShaders[shaderIndex].Get(), nullptr, 0);

        ID3D11Buffer* frameCb = frameBuffer.Get();
        ID3D11Buffer* postCb = postProcessBuffer.Get();
        context->PSSetConstantBuffers(WhaleShaderContract::kFrameCBufferRegister, 1, &frameCb);
        context->PSSetConstantBuffers(WhalePostProcessShaderLibrary::kPostProcessCBufferRegister, 1, &postCb);

        ID3D11ShaderResourceView* postInputs[2]{
            input->ShaderResourceView(),
            auxiliary ? auxiliary->ShaderResourceView() : nullptr,
        };
        context->PSSetShaderResources(WhaleShaderContract::kInputTextureRegister, 2, postInputs);
        ID3D11SamplerState* sampler = linearSampler.Get();
        context->PSSetSamplers(WhaleShaderContract::kLinearSamplerRegister, 1, &sampler);
        context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
        context->Draw(3, 0);

        ID3D11ShaderResourceView* nullInputs[2]{};
        context->PSSetShaderResources(WhaleShaderContract::kInputTextureRegister, 2, nullInputs);
        return true;
    }

    bool ExecuteCompositePass(std::wstring_view inputId, std::wstring* error) {
        auto* input = renderTargets.Find(inputId);
        if (!input || !input->Valid() || !backbufferRenderTargetView)
            return Error(error, L"Whale Scene composite resources are unavailable.");

        UnbindShaderResources();
        context->OMSetRenderTargets(0, nullptr, nullptr);
        ID3D11RenderTargetView* target = backbufferRenderTargetView.Get();
        context->OMSetRenderTargets(1, &target, nullptr);
        const float clear[4]{0.0f, 0.0f, 0.0f, 1.0f};
        context->ClearRenderTargetView(target, clear);
        SetViewport(width, height);

        context->IASetInputLayout(nullptr);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(fullscreenVertexShader.Get(), nullptr, 0);
        context->PSSetShader(copyPixelShader.Get(), nullptr, 0);
        ID3D11ShaderResourceView* inputSrv = input->ShaderResourceView();
        context->PSSetShaderResources(WhaleShaderContract::kInputTextureRegister, 1, &inputSrv);
        ID3D11SamplerState* sampler = linearSampler.Get();
        context->PSSetSamplers(WhaleShaderContract::kLinearSamplerRegister, 1, &sampler);
        context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
        context->Draw(3, 0);

        ID3D11ShaderResourceView* nullInput{};
        context->PSSetShaderResources(WhaleShaderContract::kInputTextureRegister, 1, &nullInput);
        return true;
    }

    std::wstring TextFontAssetId(const SceneComponentDefinition& component) const {
        const auto* value = runtime.GetProperty(PropertyAddress{component.id, L"fontAsset"});
        if (!value) {
            if (const auto* declared = FindComponentProperty(component, L"fontAsset"))
                value = &declared->defaultValue;
        }
        const auto* reference = value ? std::get_if<AssetReference>(value) : nullptr;
        return reference ? reference->id : std::wstring{};
    }

    bool DrawTextOverlayOnTarget(std::wstring_view targetResourceId, std::wstring* error) {
        bool anyText = false;
        for (const auto& node : definition.scene.nodes) {
            if (!IsNodeEffectivelyEnabled(definition.scene, node)) continue;
            for (const auto& component : node.components) {
                if (component.kind == ComponentKind::TextRenderer) {
                    anyText = true;
                    break;
                }
            }
            if (anyText) break;
        }
        if (!anyText) return true;
        if (!context) return Error(error, L"Whale Scene D3D11 context is unavailable for text overlay.");

        auto* colorTarget = renderTargets.Find(targetResourceId);
        if (!colorTarget || !colorTarget->Valid() || !colorTarget->Texture())
            return Error(error, L"Whale Scene text overlay render target is unavailable.");

        if (!textD2DFactory &&
            FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, textD2DFactory.GetAddressOf())))
            return Error(error, L"Cannot create Direct2D factory for D3D11 text overlay.");
        if (!textDWrite &&
            FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                       reinterpret_cast<IUnknown**>(textDWrite.GetAddressOf()))))
            return Error(error, L"Cannot create DirectWrite factory for D3D11 text overlay.");

        UnbindShaderResources();
        context->OMSetRenderTargets(0, nullptr, nullptr);

        ComPtr<IDXGISurface> surface;
        if (FAILED(colorTarget->Texture()->QueryInterface(IID_PPV_ARGS(surface.GetAddressOf()))))
            return Error(error, L"Cannot obtain DXGI surface for D3D11 text overlay.");

        const auto props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f,
            96.0f);
        ComPtr<ID2D1RenderTarget> target;
        if (FAILED(textD2DFactory->CreateDxgiSurfaceRenderTarget(surface.Get(), props, target.GetAddressOf())))
            return Error(error, L"Cannot create Direct2D surface render target for D3D11 text overlay.");
        ComPtr<ID2D1SolidColorBrush> brush;
        if (FAILED(target->CreateSolidColorBrush(D2D1::ColorF(1.f, 1.f, 1.f, 1.f), brush.GetAddressOf())))
            return Error(error, L"Cannot create Direct2D brush for D3D11 text overlay.");

        const D2D1_SIZE_F surfaceSize = D2D1::SizeF(
            static_cast<float>(colorTarget->Width()),
            static_cast<float>(colorTarget->Height()));
        const D2D1_MATRIX_3X2_F identity = D2D1::Matrix3x2F::Identity();

        ContentDataSnapshot data = WhaleTimeDataProvider::CaptureLocalTime();
        for (const auto& [path, value] : hostData) data.values[path] = value;

        target->BeginDraw();
        bool failed = false;
        std::wstring textError;
        for (const auto& node : definition.scene.nodes) {
            if (!IsNodeEffectivelyEnabled(definition.scene, node)) continue;
            bool nodeHasText = false;
            for (const auto& component : node.components) {
                if (component.kind == ComponentKind::TextRenderer) {
                    nodeHasText = true;
                    break;
                }
            }
            if (!nodeHasText) continue;

            bool clipPushed = false;
            if (const Vec4* clipValue = FindNodeClipRect(node)) {
                const NodeTransformState transformState = ReadTransformState(node, runtime);
                ClipRectQuery query;
                query.rect = ClipRectFromVec4(*clipValue);
                query.position = transformState.position;
                query.scale = transformState.scale;
                query.canvasWidth = surfaceSize.width;
                query.canvasHeight = surfaceSize.height;
                ClipRectIntersection hit;
                if (!ResolveClipRect(query, &hit)) continue;
                target->SetTransform(identity);
                target->PushAxisAlignedClip(
                    D2D1::RectF(static_cast<float>(hit.x),
                                static_cast<float>(hit.y),
                                static_cast<float>(hit.x + hit.width),
                                static_cast<float>(hit.y + hit.height)),
                    D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                clipPushed = true;
            }

            const D2D1_MATRIX_3X2_F nodeTransform =
                ResolveNodeD2DTransform(definition.scene, node, runtime, surfaceSize);
            const double nodeOpacity = ResolveNodeOpacity(definition.scene, node, runtime);

            for (const auto& component : node.components) {
                if (component.kind != ComponentKind::TextRenderer) continue;
                const std::wstring source = ReadString(runtime.GetProperty(PropertyAddress{component.id, L"value"}));
                if (source.empty()) continue;

                std::wstring text = source;
                if (source.find(L"{{") != std::wstring::npos) {
                    if (!WhaleContentDataBinding::ResolveTemplate(contentDefinition, data, source, &text, &textError)) {
                        failed = true;
                        break;
                    }
                }
                if (text.empty()) continue;

                const float fontSize = static_cast<float>(ClampSceneFontSize(
                    ReadFloat(runtime.GetProperty(PropertyAddress{component.id, L"fontSize"}), 24.0)));
                const Color4 color = ReadColor(
                    runtime.GetProperty(PropertyAddress{component.id, L"color"}), Color4{1.0, 1.0, 1.0, 1.0});
                const double opacity = std::clamp(
                    ReadFloat(runtime.GetProperty(PropertyAddress{component.id, L"opacity"}), 1.0) * nodeOpacity,
                    0.0, 1.0);
                if (opacity <= 0.0) continue;

                const std::wstring align = ReadString(runtime.GetProperty(PropertyAddress{component.id, L"align"}), L"left");
                const std::wstring verticalAlign =
                    ReadString(runtime.GetProperty(PropertyAddress{component.id, L"verticalAlign"}), L"top");
                const std::wstring requestedFamily =
                    ReadString(runtime.GetProperty(PropertyAddress{component.id, L"fontFamily"}), L"");
                const auto weight = static_cast<DWRITE_FONT_WEIGHT>(ClampSceneFontWeight(
                    ReadInt(runtime.GetProperty(PropertyAddress{component.id, L"fontWeight"}), 400)));
                const std::wstring fontAssetId = TextFontAssetId(component);

                IDWriteFontCollection* fontCollection = nullptr;
                std::wstring resolvedFamily;
                if (!packageFonts.ResolveForText(
                        fontAssetId, requestedFamily, &fontCollection, &resolvedFamily, &textError)) {
                    failed = true;
                    break;
                }

                ComPtr<IDWriteTextFormat> format;
                HRESULT hr = textDWrite->CreateTextFormat(
                    resolvedFamily.c_str(), fontCollection, weight,
                    DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                    fontSize, L"zh-CN", format.GetAddressOf());
                if (FAILED(hr) && !fontCollection && resolvedFamily != L"Segoe UI") {
                    format.Reset();
                    hr = textDWrite->CreateTextFormat(
                        L"Segoe UI", nullptr, weight,
                        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                        fontSize, L"zh-CN", format.GetAddressOf());
                }
                if (FAILED(hr) || !format) {
                    textError = L"Cannot create DirectWrite text format for D3D11 TextRenderer: " + component.id;
                    failed = true;
                    break;
                }

                format->SetTextAlignment(ToDWriteTextAlignment(ParseSceneTextAlign(align)));
                format->SetParagraphAlignment(ToDWriteParagraphAlignment(ParseSceneTextVerticalAlign(verticalAlign)));
                format->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);

                brush->SetColor(D2D1::ColorF(
                    static_cast<float>(std::clamp(color.r, 0.0, 1.0)),
                    static_cast<float>(std::clamp(color.g, 0.0, 1.0)),
                    static_cast<float>(std::clamp(color.b, 0.0, 1.0)),
                    static_cast<float>(std::clamp(color.a, 0.0, 1.0) * opacity)));

                target->SetTransform(nodeTransform);
                target->DrawText(
                    text.c_str(), static_cast<UINT32>(text.size()), format.Get(),
                    D2D1::RectF(0.0f, 0.0f, surfaceSize.width, surfaceSize.height),
                    brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);
            }
            target->SetTransform(identity);
            if (clipPushed) target->PopAxisAlignedClip();
            if (failed) break;
        }
        const HRESULT endHr = target->EndDraw();
        if (failed) return Error(error, std::move(textError));
        if (FAILED(endHr)) return Error(error, L"Direct2D EndDraw failed during D3D11 text overlay.");
        return true;
    }

    bool ExecutePresentPass(std::wstring* error) {
        context->OMSetRenderTargets(0, nullptr, nullptr);
        const HRESULT present = swapChain->Present(0, 0);
        if (present == DXGI_ERROR_DEVICE_REMOVED || present == DXGI_ERROR_DEVICE_RESET) {
            shaderGuard.RecordDeviceRemoved();
            if (hasProgrammableMaterial) shaderGuard.ForceIsolate();
            const HRESULT reason = device ? device->GetDeviceRemovedReason() : present;
            return Error(error, L"Whale Scene GPU device was removed/reset, HRESULT=" + std::to_wstring(reason));
        }
        if (FAILED(present)) {
            shaderGuard.RecordFrameFault();
            return Error(error, L"Whale Scene D3D11 Present failed.");
        }
        shaderGuard.RecordHealthyFrame();
        return true;
    }

    bool Draw(float timeSeconds, std::wstring* error) {
        const auto* sceneColor = renderTargets.Find(kSceneColorResource);
        if (!loaded || !context || !swapChain || !backbufferRenderTargetView ||
            !sceneColor || !sceneColor->Valid())
            return Error(error, L"Whale Scene D3D11 renderer is not loaded.");

        RECT rect{};
        if (!GetClientRect(window, &rect)) return Error(error, L"Cannot query Whale Scene D3D11 surface size.");
        const auto nextWidth = static_cast<unsigned>(std::max<LONG>(1, rect.right - rect.left));
        const auto nextHeight = static_cast<unsigned>(std::max<LONG>(1, rect.bottom - rect.top));
        if (nextWidth != width || nextHeight != height) {
            if (!Resize(nextWidth, nextHeight, error)) return false;
        }

        if (WhaleSceneRuntimeModel::FindInput(definition, L"input://frame/time")) {
            std::wstring inputError;
            if (!runtime.SetInput(L"input://frame/time", static_cast<double>(timeSeconds), &inputError))
                return Error(error, inputError);
        } else {
            std::wstring timelineError;
            if (!runtime.AdvanceTimeline(static_cast<double>(timeSeconds), &timelineError))
                return Error(error, timelineError);
        }

        POINT mouse{};
        GetCursorPos(&mouse);
        ScreenToClient(window, &mouse);
        const float mouseX = static_cast<float>(mouse.x);
        const float mouseY = static_cast<float>(mouse.y);
        const float velocityX = hasPreviousMouse ? mouseX - static_cast<float>(previousMouse.x) : 0.0f;
        const float velocityY = hasPreviousMouse ? mouseY - static_cast<float>(previousMouse.y) : 0.0f;
        previousMouse = mouse;
        hasPreviousMouse = true;

        FrameConstants frame{};
        frame.time = timeSeconds;
        frame.deltaTime = hasPreviousTime ? std::max(0.0f, timeSeconds - previousTime) : 0.0f;
        frame.resolution[0] = static_cast<float>(width);
        frame.resolution[1] = static_cast<float>(height);
        frame.mousePosition[0] = mouseX;
        frame.mousePosition[1] = mouseY;
        frame.mouseVelocity[0] = velocityX;
        frame.mouseVelocity[1] = velocityY;
        frame.audioVolume = static_cast<float>(std::clamp(ReadFloat(runtime.GetInput(inputbus::kAudioLevel), 0.0), 0.0, 1.0));
        frame.audioBass = static_cast<float>(std::clamp(ReadFloat(runtime.GetInput(inputbus::kAudioBass), 0.0), 0.0, 1.0));
        frame.audioMid = static_cast<float>(std::clamp(ReadFloat(runtime.GetInput(inputbus::kAudioMid), 0.0), 0.0, 1.0));
        frame.audioTreble = static_cast<float>(std::clamp(ReadFloat(runtime.GetInput(inputbus::kAudioTreble), 0.0), 0.0, 1.0));
        previousTime = timeSeconds;
        hasPreviousTime = true;

        if (!definition.particleEmitters.empty()) {
            ParticleSimulationInputs simInputs{};
            simInputs.surfaceWidth = static_cast<double>(width);
            simInputs.surfaceHeight = static_cast<double>(height);
            simInputs.timeSeconds = static_cast<double>(timeSeconds);
            simInputs.mouseX = static_cast<double>(mouseX);
            simInputs.mouseY = static_cast<double>(mouseY);
            simInputs.hasMouse = hasPreviousMouse;
            simInputs.audioLevel = static_cast<double>(frame.audioVolume);
            simInputs.audioBass = static_cast<double>(frame.audioBass);
            std::wstring particleError;
            if (!particleRuntime.Advance(static_cast<double>(frame.deltaTime), simInputs, &particleError))
                return Error(error, particleError);
        }

        WhaleGpuParameterBlock parameters{};
        std::wstring parameterError;
        if (!WhaleGpuParameterPacker::Pack(definition, runtime, &parameters, &parameterError))
            return Error(error, parameterError);

        for (const auto passIndex : compiledGraph.passOrder) {
            const auto& pass = renderGraph.passes[passIndex];
            if (!pass.enabled) continue;
            switch (pass.kind) {
                case RenderPassKind::Scene2D:
                case RenderPassKind::Programmable:
                    if (!ExecuteScenePass(frame, parameters, error)) return false;
                    break;
                case RenderPassKind::Particle:
                    if (!ExecuteParticlePass(pass, static_cast<double>(timeSeconds), error)) return false;
                    break;
                case RenderPassKind::PostProcess: {
                    const auto* postPass = WhalePostProcessCompiler::FindPass(postProcessPlan, pass.id);
                    if (!postPass) return Error(error, L"RenderGraph post-process pass has no compiled effect plan: " + pass.id);
                    if (!ExecutePostProcessPass(*postPass, timeSeconds, error)) return false;
                    break;
                }
                case RenderPassKind::Composite:
                    if (pass.reads.size() != 1)
                        return Error(error, L"Whale Scene composite pass requires exactly one color input.");
                    if (!DrawTextOverlayOnTarget(pass.reads.front(), error)) return false;
                    if (!ExecuteCompositePass(pass.reads.front(), error)) return false;
                    break;
                case RenderPassKind::Present:
                    if (!ExecutePresentPass(error)) return false;
                    break;
                case RenderPassKind::Clear:
                    return Error(error, L"Whale Scene render graph contains an unsupported pass kind for the current runtime.");
            }
        }

        UnbindShaderResources();
        runtime.MarkPaintReady();
        lastError.clear();
        if (error) error->clear();
        return true;
    }

    bool SetDataValue(std::wstring_view path, PropertyValue value, std::wstring* error) {
        if (!loaded) return Error(error, L"Whale Scene D3D11 renderer is not loaded.");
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

    bool Resize(unsigned nextWidth, unsigned nextHeight, std::wstring* error) {
        if (!swapChain || !context) return Error(error, L"Whale Scene D3D11 swap-chain is not available.");
        nextWidth = std::max(1u, nextWidth);
        nextHeight = std::max(1u, nextHeight);

        UnbindShaderResources();
        context->OMSetRenderTargets(0, nullptr, nullptr);
        renderTargets.Reset();
        backbufferRenderTargetView.Reset();

        const HRESULT hr = swapChain->ResizeBuffers(0, nextWidth, nextHeight, DXGI_FORMAT_UNKNOWN, 0);
        if (FAILED(hr)) return Error(error, L"Cannot resize Whale Scene D3D11 swap-chain.");
        width = nextWidth;
        height = nextHeight;
        if (!CreateBackbuffer(error)) return false;
        if (definition.scene.spatial == SceneSpatialMode::ThreeD && !CreateDepthBuffer(error)) return false;

        std::wstring poolError;
        if (!renderTargets.Build(device.Get(), renderGraph, width, height, &poolError))
            return Error(error, poolError.empty() ? L"Cannot rebuild Whale Scene render targets." : poolError);
        return true;
    }

    void Reset() noexcept {
        if (context) {
            UnbindShaderResources();
            context->OMSetRenderTargets(0, nullptr, nullptr);
            context->ClearState();
            context->Flush();
        }
        particleRenderer.Reset();
        particleRuntime.Reset();
        packageFonts.Reset();
        sprites.clear();
        meshes3D.clear();
        emitterTextures.clear();
        textureCache.clear();
        for (auto& shader : postProcessShaders) shader.Reset();
        renderTargets.Reset();
        for (auto& state : blendStates) state.Reset();
        scissorRasterizerState.Reset();
        rasterizerState3D.Reset();
        depthStencilState3D.Reset();
        depthStencilView.Reset();
        depthStencilTexture.Reset();
        linearSampler.Reset();
        meshSkin3DBuffer.Reset();
        skinPaletteScratch.clear();
        meshObject3DBuffer.Reset();
        scene3DBuffer.Reset();
        postProcessBuffer.Reset();
        effectBuffer.Reset();
        parameterBuffer.Reset();
        objectBuffer.Reset();
        frameBuffer.Reset();
        copyPixelShader.Reset();
        builtinEffectPixelShader.Reset();
        builtinTexturedPixelShader.Reset();
        builtinSolidPixelShader.Reset();
        scene3DPixelShader.Reset();
        scene3DVertexShader.Reset();
        scene3DInputLayout.Reset();
        puppetVertexShader.Reset();
        puppetInputLayout.Reset();
        builtinSceneVertexShader.Reset();
        fullscreenVertexShader.Reset();
        backbufferRenderTargetView.Reset();
        swapChain.Reset();
        context.Reset();
        device.Reset();
        activeColorProfile = SwapChainColorProfile::SdrBgra8;
        shaderGuard.Reset();
        runtime.Reset();
        hostData.clear();
        assets.Clear();
        definition = {};
        contentDefinition = {};
        package = {};
        postProcessPlan = {};
        renderGraph = {};
        compiledGraph = {};
        lastError.clear();
        width = 0;
        height = 0;
        previousTime = 0.0f;
        hasPreviousTime = false;
        previousMouse = {};
        hasPreviousMouse = false;
        hasProgrammableMaterial = false;
        loaded = false;
        window = nullptr;
    }
};

WhaleSceneD3D11Renderer::WhaleSceneD3D11Renderer() : impl_(std::make_unique<Impl>()) {}
WhaleSceneD3D11Renderer::~WhaleSceneD3D11Renderer() = default;

bool WhaleSceneD3D11Renderer::Load(const fs::path& packageRoot, HWND window, std::wstring* error) {
    return impl_->Load(packageRoot, window, error);
}

bool WhaleSceneD3D11Renderer::Draw(float timeSeconds, std::wstring* error) {
    return impl_->Draw(timeSeconds, error);
}

bool WhaleSceneD3D11Renderer::Resize(unsigned width, unsigned height, std::wstring* error) {
    return impl_->Resize(width, height, error);
}

bool WhaleSceneD3D11Renderer::SetDataValue(std::wstring_view path, PropertyValue value, std::wstring* error) {
    return impl_->SetDataValue(path, std::move(value), error);
}

void WhaleSceneD3D11Renderer::ClearDataValues() noexcept {
    impl_->ClearDataValues();
}

void WhaleSceneD3D11Renderer::Reset() noexcept { impl_->Reset(); }
WhaleSceneRuntime* WhaleSceneD3D11Renderer::Runtime() noexcept {
    // Same seam as the D2D renderer: the host publishes audio/pointer input through
    // InputBusPublisher against this pointer rather than re-implementing the
    // declared-channel rule.
    return impl_ && impl_->loaded ? &impl_->runtime : nullptr;
}
bool WhaleSceneD3D11Renderer::Loaded() const noexcept { return impl_->loaded; }
bool WhaleSceneD3D11Renderer::UsesProgrammableMaterial() const noexcept {
    return impl_->hasProgrammableMaterial;
}

std::wstring WhaleSceneD3D11Renderer::PackageId() const {
    if (!impl_->loaded) return {};
    std::wstring result;
    for (unsigned char ch : impl_->package.manifest.id) result.push_back(static_cast<wchar_t>(ch));
    return result;
}

std::wstring WhaleSceneD3D11Renderer::LastErrorText() const { return impl_->lastError; }

bool WhaleSceneD3D11Renderer::ReadBackPixels(std::vector<unsigned char>* bgra, unsigned* width,
                                            unsigned* height, std::wstring* error) {
    return impl_ && impl_->ReadBackPixels(bgra, width, height, error);
}

bool WhaleSceneD3D11Renderer::SelfTest() {
    return TransformMathSelfTest() && WhaleRenderGraph::SelfTest() && WhalePostProcessCompiler::SelfTest() &&
           WhalePostProcessShaderLibrary::SelfTest() && WhaleShaderContract::SelfTest() &&
           WhaleGpuParameterPacker::SelfTest() && WhaleParticleSerializer::SelfTest() &&
           WhaleParticleRuntime::SelfTest() && WhaleD3D11ParticleRenderer::SelfTest() &&
           WhaleD3D11TextureLoader::SelfTestPathPolicy() && WhaleD3D11RenderTargetPool::SelfTest();
}

} // namespace whaledesk::content
