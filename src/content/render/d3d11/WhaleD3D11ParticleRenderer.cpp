#include "whaledesk/WhaleD3D11ParticleRenderer.h"
#include "whaledesk/WhaleSpriteBlendMode.h"

#include <d3dcompiler.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace whaledesk::content {
namespace {

bool Fail(std::wstring* error, std::wstring message) {
    if (error) *error = std::move(message);
    return false;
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

bool CompileShader(
    std::string_view source,
    const char* entry,
    const char* target,
    ID3DBlob** bytecode,
    std::wstring* error) {
    if (!bytecode) return Fail(error, L"Particle shader output is null.");
    *bytecode = nullptr;
    ComPtr<ID3DBlob> diagnostics;
    const UINT flags = D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3;
    const HRESULT hr = D3DCompile(
        source.data(), source.size(), "WhaleParticle", nullptr, nullptr,
        entry, target, flags, 0, bytecode, diagnostics.GetAddressOf());
    if (FAILED(hr)) {
        std::wstring message = L"Particle HLSL compile failed";
        if (diagnostics && diagnostics->GetBufferPointer() && diagnostics->GetBufferSize()) {
            message += L": ";
            message += Utf8Diagnostic(diagnostics->GetBufferPointer(), diagnostics->GetBufferSize());
        }
        return Fail(error, std::move(message));
    }
    return true;
}

constexpr std::string_view kParticleShader = R"HLSL(
cbuffer WhaleParticleFrame : register(b0)
{
    float2 WhaleParticleResolution;
    uint WhaleParticleBaseInstance;
    uint WhaleParticleReserved;
};

struct WhaleParticleInstance
{
    float2 position;
    float2 size;
    float4 color;
    float rotation;
    float shape;
    float premultiply;
    float reserved;
    float4 uvRect;
};

Texture2D WhaleParticleTexture : register(t1);
SamplerState WhaleParticleLinearSampler : register(s0);
StructuredBuffer<WhaleParticleInstance> WhaleParticles : register(t2);

struct WhaleParticleVsOut
{
    float4 position : SV_Position;
    float2 local : TEXCOORD0;
    float2 uv : TEXCOORD1;
    float4 color : COLOR0;
    nointerpolation float shape : TEXCOORD2;
    nointerpolation float premultiply : TEXCOORD3;
};

WhaleParticleVsOut WhaleParticleVS(uint vertexId : SV_VertexID, uint instanceId : SV_InstanceID)
{
    static const float2 corners[6] = {
        float2(-0.5, -0.5), float2(0.5, -0.5), float2(-0.5, 0.5),
        float2(-0.5, 0.5), float2(0.5, -0.5), float2(0.5, 0.5)
    };

    const WhaleParticleInstance item = WhaleParticles[WhaleParticleBaseInstance + instanceId];
    const float2 corner = corners[vertexId];
    const float2 scaled = corner * item.size;
    const float c = cos(item.rotation);
    const float s = sin(item.rotation);
    const float2 rotated = float2(scaled.x * c - scaled.y * s, scaled.x * s + scaled.y * c);
    const float2 pixel = item.position + rotated;
    const float2 safeResolution = max(WhaleParticleResolution, float2(1.0, 1.0));

    WhaleParticleVsOut output;
    output.position = float4(
        pixel.x / safeResolution.x * 2.0 - 1.0,
        1.0 - pixel.y / safeResolution.y * 2.0,
        0.0,
        1.0);
    output.local = corner;
    output.uv = lerp(item.uvRect.xy, item.uvRect.zw, corner + 0.5);
    output.color = item.color;
    output.shape = item.shape;
    output.premultiply = item.premultiply;
    return output;
}

float4 WhaleParticlePS(WhaleParticleVsOut input) : SV_Target
{
    float4 outColor = input.color;
    if (input.shape > 1.5)
    {
        // shape=2: textured / spritesheet quad sampled from t1.
        outColor *= WhaleParticleTexture.Sample(WhaleParticleLinearSampler, input.uv);
    }
    else if (input.shape <= 0.5)
    {
        // shape=0: soft ellipse. shape=1 is an opaque solid rectangle.
        const float distanceFromCenter = length(input.local);
        const float edge = 1.0 - smoothstep(0.38, 0.5, distanceFromCenter);
        outColor.a *= edge;
    }
    if (input.premultiply > 0.5)
    {
        outColor.rgb *= outColor.a;
    }
    return outColor;
}
)HLSL";

constexpr std::string_view kCopyShader = R"HLSL(
Texture2D WhaleParticleSceneColor : register(t0);
SamplerState WhaleParticleLinearSampler : register(s0);

struct WhaleCopyVsOut
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

WhaleCopyVsOut WhaleParticleCopyVS(uint vertexId : SV_VertexID)
{
    float2 position;
    if (vertexId == 0) position = float2(-1.0, -1.0);
    else if (vertexId == 1) position = float2(-1.0, 3.0);
    else position = float2(3.0, -1.0);

    WhaleCopyVsOut output;
    output.position = float4(position, 0.0, 1.0);
    output.uv = float2((position.x + 1.0) * 0.5, 1.0 - (position.y + 1.0) * 0.5);
    return output;
}

float4 WhaleParticleCopyPS(WhaleCopyVsOut input) : SV_Target
{
    return WhaleParticleSceneColor.Sample(WhaleParticleLinearSampler, input.uv);
}
)HLSL";

struct alignas(16) ParticleFrameConstants {
    float resolution[2]{};
    std::uint32_t baseInstance{};
    std::uint32_t reserved{};
};
static_assert(sizeof(ParticleFrameConstants) == 16);

struct alignas(16) ParticleGpuInstance {
    float position[2]{};
    float size[2]{};
    float color[4]{};
    float rotation{};
    float shape{};
    float premultiply{};
    float reserved{};
    float uvRect[4]{0.0f, 0.0f, 1.0f, 1.0f};
};
static_assert(sizeof(ParticleGpuInstance) == 64);

struct ParticleDrawBatch {
    std::uint32_t baseInstance{};
    std::uint32_t count{};
    SpriteBlendMode blendMode{SpriteBlendMode::Normal};
    ID3D11ShaderResourceView* texture{};
};

} // namespace

struct WhaleD3D11ParticleRenderer::Impl {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11Buffer> particleBuffer;
    ComPtr<ID3D11ShaderResourceView> particleBufferView;
    ComPtr<ID3D11Buffer> frameBuffer;
    ComPtr<ID3D11VertexShader> particleVertexShader;
    ComPtr<ID3D11PixelShader> particlePixelShader;
    ComPtr<ID3D11VertexShader> copyVertexShader;
    ComPtr<ID3D11PixelShader> copyPixelShader;
    ComPtr<ID3D11SamplerState> linearSampler;
    std::array<ComPtr<ID3D11BlendState>, kSpriteBlendModeCount> blendStates;
    std::uint32_t capacity{};
    bool initialized{};

    bool Error(std::wstring* error, std::wstring message) {
        return Fail(error, std::move(message));
    }

    bool CreateBuffers(std::uint32_t nextCapacity, std::wstring* error) {
        D3D11_BUFFER_DESC particleDesc{};
        particleDesc.ByteWidth = static_cast<UINT>(sizeof(ParticleGpuInstance) * nextCapacity);
        particleDesc.Usage = D3D11_USAGE_DYNAMIC;
        particleDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        particleDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        particleDesc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        particleDesc.StructureByteStride = sizeof(ParticleGpuInstance);
        if (FAILED(device->CreateBuffer(&particleDesc, nullptr, particleBuffer.GetAddressOf())))
            return Error(error, L"Cannot create Whale particle structured buffer.");

        D3D11_SHADER_RESOURCE_VIEW_DESC particleViewDesc{};
        particleViewDesc.Format = DXGI_FORMAT_UNKNOWN;
        particleViewDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        particleViewDesc.Buffer.FirstElement = 0;
        particleViewDesc.Buffer.NumElements = nextCapacity;
        if (FAILED(device->CreateShaderResourceView(
                particleBuffer.Get(), &particleViewDesc, particleBufferView.GetAddressOf())))
            return Error(error, L"Cannot create Whale particle structured-buffer SRV.");

        D3D11_BUFFER_DESC frameDesc{};
        frameDesc.ByteWidth = sizeof(ParticleFrameConstants);
        frameDesc.Usage = D3D11_USAGE_DYNAMIC;
        frameDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        frameDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(device->CreateBuffer(&frameDesc, nullptr, frameBuffer.GetAddressOf())))
            return Error(error, L"Cannot create Whale particle frame constant buffer.");
        return true;
    }

    bool CreateShaders(std::wstring* error) {
        ComPtr<ID3DBlob> particleVsCode;
        ComPtr<ID3DBlob> particlePsCode;
        ComPtr<ID3DBlob> copyVsCode;
        ComPtr<ID3DBlob> copyPsCode;

        if (!CompileShader(kParticleShader, "WhaleParticleVS", "vs_5_0", particleVsCode.GetAddressOf(), error) ||
            !CompileShader(kParticleShader, "WhaleParticlePS", "ps_5_0", particlePsCode.GetAddressOf(), error) ||
            !CompileShader(kCopyShader, "WhaleParticleCopyVS", "vs_5_0", copyVsCode.GetAddressOf(), error) ||
            !CompileShader(kCopyShader, "WhaleParticleCopyPS", "ps_5_0", copyPsCode.GetAddressOf(), error))
            return false;

        if (FAILED(device->CreateVertexShader(
                particleVsCode->GetBufferPointer(), particleVsCode->GetBufferSize(), nullptr,
                particleVertexShader.GetAddressOf())))
            return Error(error, L"Cannot create Whale particle vertex shader.");
        if (FAILED(device->CreatePixelShader(
                particlePsCode->GetBufferPointer(), particlePsCode->GetBufferSize(), nullptr,
                particlePixelShader.GetAddressOf())))
            return Error(error, L"Cannot create Whale particle pixel shader.");
        if (FAILED(device->CreateVertexShader(
                copyVsCode->GetBufferPointer(), copyVsCode->GetBufferSize(), nullptr,
                copyVertexShader.GetAddressOf())))
            return Error(error, L"Cannot create Whale particle copy vertex shader.");
        if (FAILED(device->CreatePixelShader(
                copyPsCode->GetBufferPointer(), copyPsCode->GetBufferSize(), nullptr,
                copyPixelShader.GetAddressOf())))
            return Error(error, L"Cannot create Whale particle copy pixel shader.");
        return true;
    }

    bool CreateStates(std::wstring* error) {
        D3D11_SAMPLER_DESC sampler{};
        sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sampler.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampler.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampler.MaxLOD = D3D11_FLOAT32_MAX;
        if (FAILED(device->CreateSamplerState(&sampler, linearSampler.GetAddressOf())))
            return Error(error, L"Cannot create Whale particle sampler.");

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
                return Error(error, L"Cannot create Whale particle blend state.");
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
        return true;
    }

    bool UploadFrame(
        ID3D11DeviceContext* context,
        std::uint32_t width,
        std::uint32_t height,
        std::uint32_t baseInstance,
        std::wstring* error) {
        ParticleFrameConstants constants{};
        constants.resolution[0] = static_cast<float>(std::max(1u, width));
        constants.resolution[1] = static_cast<float>(std::max(1u, height));
        constants.baseInstance = baseInstance;
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context->Map(frameBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
            return Error(error, L"Cannot upload Whale particle frame constants.");
        *static_cast<ParticleFrameConstants*>(mapped.pData) = constants;
        context->Unmap(frameBuffer.Get(), 0);
        return true;
    }

    bool UploadParticles(
        ID3D11DeviceContext* context,
        const WhaleParticleRuntime& runtime,
        std::span<const AnalyticParticleSample> analyticSamples,
        std::span<ID3D11ShaderResourceView* const> emitterTextures,
        std::vector<ParticleDrawBatch>* batches,
        std::wstring* error) {
        if (batches) batches->clear();

        std::size_t analyticInstances = 0;
        for (const auto& sample : analyticSamples)
            analyticInstances += sample.cross ? 3u : 1u;
        const auto& particles = runtime.Particles();
        const std::size_t total = particles.size() + analyticInstances;
        if (total > capacity)
            return Error(error, L"Live + analytic particle instances exceed the GPU particle-buffer capacity.");
        if (total == 0) return true;

        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context->Map(particleBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
            return Error(error, L"Cannot map Whale particle structured buffer.");
        auto* output = static_cast<ParticleGpuInstance*>(mapped.pData);
        std::size_t index = 0;

        auto write = [&](double x, double y, double width, double height,
                         const Color4& color, float rotation, float shape,
                         float premultiply, float u0, float v0, float u1, float v1) {
            auto& gpu = output[index++];
            gpu.position[0] = static_cast<float>(x);
            gpu.position[1] = static_cast<float>(y);
            gpu.size[0] = static_cast<float>(std::max(0.0, width));
            gpu.size[1] = static_cast<float>(std::max(0.0, height));
            gpu.color[0] = static_cast<float>(color.r);
            gpu.color[1] = static_cast<float>(color.g);
            gpu.color[2] = static_cast<float>(color.b);
            gpu.color[3] = static_cast<float>(color.a);
            gpu.rotation = rotation;
            gpu.shape = shape;
            gpu.premultiply = premultiply;
            gpu.reserved = 0.0f;
            gpu.uvRect[0] = u0;
            gpu.uvRect[1] = v0;
            gpu.uvRect[2] = u1;
            gpu.uvRect[3] = v1;
        };

        const std::size_t emitterCount = runtime.EmitterCount();
        std::vector<std::vector<std::size_t>> grouped(emitterCount);
        for (std::size_t i = 0; i < particles.size(); ++i) {
            const std::size_t emitterIdx = particles[i].emitterIndex;
            if (emitterIdx < grouped.size()) grouped[emitterIdx].push_back(i);
        }

        for (std::size_t emitterIdx = 0; emitterIdx < grouped.size(); ++emitterIdx) {
            const auto& bucket = grouped[emitterIdx];
            if (bucket.empty()) continue;
            const auto* emitter = runtime.EmitterDefinition(emitterIdx);
            SpriteBlendMode blendMode = SpriteBlendMode::Normal;
            if (emitter && !emitter->blendMode.empty()) {
                ParseSpriteBlendMode(emitter->blendMode, &blendMode);
            }
            const float premultiply = SpriteBlendModeRequiresPremultipliedRgb(blendMode) ? 1.0f : 0.0f;
            ID3D11ShaderResourceView* tex = emitterIdx < emitterTextures.size() ? emitterTextures[emitterIdx] : nullptr;
            const float shape = tex ? 2.0f : 0.0f;
            const std::uint32_t cols = emitter ? std::max<std::uint32_t>(1u, emitter->spriteCols) : 1u;
            const std::uint32_t rows = emitter ? std::max<std::uint32_t>(1u, emitter->spriteRows) : 1u;
            const std::uint32_t totalFrames = cols * rows;
            const float invCols = 1.0f / static_cast<float>(cols);
            const float invRows = 1.0f / static_cast<float>(rows);

            const auto batchBase = static_cast<std::uint32_t>(index);
            for (const std::size_t particleIdx : bucket) {
                const auto& particle = particles[particleIdx];
                const double baseSize = std::max(0.0, particle.size);
                const double stretch = std::max(1.0, particle.stretchFactor);
                const std::uint32_t frame = particle.spriteFrame % totalFrames;
                const std::uint32_t col = frame % cols;
                const std::uint32_t row = frame / cols;
                const float u0 = static_cast<float>(col) * invCols;
                const float v0 = static_cast<float>(row) * invRows;
                const float u1 = static_cast<float>(col + 1u) * invCols;
                const float v1 = static_cast<float>(row + 1u) * invRows;
                write(particle.position.x, particle.position.y,
                      baseSize * stretch, baseSize,
                      particle.color, static_cast<float>(particle.rotationRadians),
                      shape, premultiply, u0, v0, u1, v1);
            }
            if (batches) {
                batches->push_back(ParticleDrawBatch{
                    batchBase,
                    static_cast<std::uint32_t>(index - batchBase),
                    blendMode,
                    tex,
                });
            }
        }

        if (!analyticSamples.empty()) {
            const auto analyticBase = static_cast<std::uint32_t>(index);
            for (const auto& sample : analyticSamples) {
                const double rx = std::max(0.0, sample.radiusX);
                const double ry = std::max(0.0, sample.radiusY);
                write(sample.x, sample.y, rx * 2.0, ry * 2.0, sample.color, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f);
                if (sample.cross) {
                    const double radius = std::max(rx, ry);
                    // D2D uses DrawLine(..., 1.0f) from -radius*3 to +radius*3.
                    // Two opaque 1px rectangles are the D3D11 equivalent.
                    write(sample.x, sample.y, radius * 6.0, 1.0, sample.color, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f);
                    write(sample.x, sample.y, 1.0, radius * 6.0, sample.color, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f);
                }
            }
            if (batches && index > analyticBase) {
                batches->push_back(ParticleDrawBatch{
                    analyticBase,
                    static_cast<std::uint32_t>(index - analyticBase),
                    SpriteBlendMode::Normal,
                    nullptr,
                });
            }
        }

        context->Unmap(particleBuffer.Get(), 0);
        return true;
    }

    void SetViewport(ID3D11DeviceContext* context, std::uint32_t width, std::uint32_t height) noexcept {
        D3D11_VIEWPORT viewport{};
        viewport.Width = static_cast<float>(std::max(1u, width));
        viewport.Height = static_cast<float>(std::max(1u, height));
        viewport.MinDepth = 0.0f;
        viewport.MaxDepth = 1.0f;
        context->RSSetViewports(1, &viewport);
    }

    bool Draw(
        ID3D11DeviceContext* context,
        ID3D11RenderTargetView* output,
        ID3D11ShaderResourceView* sceneColor,
        std::uint32_t width,
        std::uint32_t height,
        const WhaleParticleRuntime& particles,
        std::span<const AnalyticParticleSample> analyticSamples,
        std::span<ID3D11ShaderResourceView* const> emitterTextures,
        std::wstring* error) {
        if (!initialized || !context || !output || !sceneColor || !particles.Initialized())
            return Error(error, L"Whale particle renderer draw state is incomplete.");
        std::vector<ParticleDrawBatch> batches;
        if (!UploadParticles(context, particles, analyticSamples, emitterTextures, &batches, error))
            return false;

        ID3D11ShaderResourceView* nullSrvs[3]{};
        context->VSSetShaderResources(0, 3, nullSrvs);
        context->PSSetShaderResources(0, 3, nullSrvs);
        context->OMSetRenderTargets(1, &output, nullptr);
        SetViewport(context, width, height);
        context->IASetInputLayout(nullptr);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

        // First copy the previous scene color into this pass's single-writer
        // output target. Particle instances are then composited per emitter batch.
        context->VSSetShader(copyVertexShader.Get(), nullptr, 0);
        context->PSSetShader(copyPixelShader.Get(), nullptr, 0);
        context->PSSetShaderResources(0, 1, &sceneColor);
        ID3D11SamplerState* sampler = linearSampler.Get();
        context->PSSetSamplers(0, 1, &sampler);
        context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
        context->Draw(3, 0);
        ID3D11ShaderResourceView* nullScene{};
        context->PSSetShaderResources(0, 1, &nullScene);

        if (!batches.empty()) {
            context->VSSetShader(particleVertexShader.Get(), nullptr, 0);
            context->PSSetShader(particlePixelShader.Get(), nullptr, 0);
            ID3D11Buffer* frame = frameBuffer.Get();
            context->VSSetConstantBuffers(0, 1, &frame);
            ID3D11ShaderResourceView* particleView = particleBufferView.Get();
            context->VSSetShaderResources(2, 1, &particleView);
            context->PSSetSamplers(0, 1, &sampler);
            const float blendFactor[4]{};

            for (const auto& batch : batches) {
                if (batch.count == 0) continue;
                if (!UploadFrame(context, width, height, batch.baseInstance, error)) {
                    ID3D11ShaderResourceView* nullTex{};
                    context->PSSetShaderResources(1, 1, &nullTex);
                    context->VSSetShaderResources(2, 1, &nullTex);
                    context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
                    return false;
                }
                ID3D11BlendState* blendState = blendStates[SpriteBlendModeIndex(batch.blendMode)].Get();
                context->OMSetBlendState(blendState, blendFactor, 0xFFFFFFFFu);
                ID3D11ShaderResourceView* batchTex = batch.texture;
                context->PSSetShaderResources(1, 1, &batchTex);
                context->DrawInstanced(6, batch.count, 0, 0);
            }

            ID3D11ShaderResourceView* nullTex{};
            context->PSSetShaderResources(1, 1, &nullTex);
            context->VSSetShaderResources(2, 1, &nullTex);
        }

        context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
        if (error) error->clear();
        return true;
    }

    void Reset() noexcept {
        for (auto& state : blendStates) state.Reset();
        linearSampler.Reset();
        copyPixelShader.Reset();
        copyVertexShader.Reset();
        particlePixelShader.Reset();
        particleVertexShader.Reset();
        frameBuffer.Reset();
        particleBufferView.Reset();
        particleBuffer.Reset();
        device.Reset();
        capacity = 0;
        initialized = false;
    }
};

WhaleD3D11ParticleRenderer::WhaleD3D11ParticleRenderer() : impl_(std::make_unique<Impl>()) {}
WhaleD3D11ParticleRenderer::~WhaleD3D11ParticleRenderer() = default;

bool WhaleD3D11ParticleRenderer::Initialize(
    ID3D11Device* device,
    std::uint32_t maxParticles,
    std::wstring* error) {
    impl_->Reset();
    if (!device) return Fail(error, L"Whale particle renderer device is null.");
    if (maxParticles == 0 || maxParticles > WhaleD3D11ParticleRenderer::kMaxGpuInstances)
        return Fail(error, L"Whale particle renderer capacity exceeds the GPU instance budget.");

    impl_->device = device;
    impl_->capacity = maxParticles;
    if (!impl_->CreateBuffers(maxParticles, error) ||
        !impl_->CreateShaders(error) ||
        !impl_->CreateStates(error)) {
        impl_->Reset();
        return false;
    }
    impl_->initialized = true;
    if (error) error->clear();
    return true;
}

bool WhaleD3D11ParticleRenderer::Draw(
    ID3D11DeviceContext* context,
    ID3D11RenderTargetView* output,
    ID3D11ShaderResourceView* sceneColor,
    std::uint32_t width,
    std::uint32_t height,
    const WhaleParticleRuntime& particles,
    std::span<const AnalyticParticleSample> analyticSamples,
    std::wstring* error,
    std::span<ID3D11ShaderResourceView* const> emitterTextures) {
    return impl_->Draw(
        context, output, sceneColor, width, height, particles, analyticSamples, emitterTextures, error);
}

void WhaleD3D11ParticleRenderer::Reset() noexcept { impl_->Reset(); }
bool WhaleD3D11ParticleRenderer::Initialized() const noexcept { return impl_->initialized; }
std::uint32_t WhaleD3D11ParticleRenderer::Capacity() const noexcept { return impl_->capacity; }

bool WhaleD3D11ParticleRenderer::SelfTest() {
    return sizeof(ParticleGpuInstance) == 64 &&
           WhaleSceneRuntimeModel::kMaxParticlesPerScene >= WhaleSceneRuntimeModel::kMaxParticlesPerEmitter &&
           kMaxGpuInstances >= WhaleSceneRuntimeModel::kMaxParticlesPerScene;
}

} // namespace whaledesk::content
