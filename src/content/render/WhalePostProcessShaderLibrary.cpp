#include "whaledesk/WhalePostProcessShaderLibrary.h"

#include "whaledesk/WhaleShaderContract.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace whaledesk::content {
namespace {

std::string Header() {
    std::string source(WhaleShaderContract::HlslPreamble());
    source += R"HLSL(
cbuffer WhalePostProcess : register(b3)
{
    float WhalePostAmount;
    float WhalePostRadius;
    float WhalePostSoftness;
    float WhalePostTime;
    float2 WhalePostTexelSize;
    float2 WhalePostReserved;
};

// Post-process passes use the standard t0 input and may use t1 as an
// engine-wired auxiliary branch. The scene/material contract still exposes t1
// as WhaleMaskTexture; this alias keeps package HLSL ABI stable while the
// built-in post-process runtime can express branch/combine effects.
#define WhalePostAuxTexture WhaleMaskTexture

struct WhaleVertexOutput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};
)HLSL";
    return source;
}

std::string CopyBody() {
    return R"HLSL(
float4 WhalePostProcessMain(WhaleVertexOutput input) : SV_Target
{
    return WhaleInputTexture.Sample(WhaleLinearSampler, input.uv);
}
)HLSL";
}

std::string VignetteBody() {
    return R"HLSL(
float4 WhalePostProcessMain(WhaleVertexOutput input) : SV_Target
{
    float4 color = WhaleInputTexture.Sample(WhaleLinearSampler, input.uv);
    float2 p = input.uv * 2.0 - 1.0;
    float distanceFromCenter = length(p);
    float edge = saturate((distanceFromCenter - WhalePostRadius) / max(WhalePostSoftness, 0.0001));
    color.rgb *= 1.0 - saturate(edge * WhalePostAmount);
    return color;
}
)HLSL";
}

std::string NoiseBody() {
    return R"HLSL(
float WhaleHash(float2 p)
{
    return frac(sin(dot(p, float2(12.9898, 78.233)) + WhalePostTime * 19.19) * 43758.5453);
}

float4 WhalePostProcessMain(WhaleVertexOutput input) : SV_Target
{
    float4 color = WhaleInputTexture.Sample(WhaleLinearSampler, input.uv);
    float noise = WhaleHash(input.uv * max(WhaleResolution, float2(1.0, 1.0))) - 0.5;
    color.rgb += noise * WhalePostAmount * 0.12;
    return color;
}
)HLSL";
}

std::string ColorMatrixBody() {
    return R"HLSL(
float4 WhalePostProcessMain(WhaleVertexOutput input) : SV_Target
{
    float4 color = WhaleInputTexture.Sample(WhaleLinearSampler, input.uv);
    float luminance = dot(color.rgb, float3(0.2126, 0.7152, 0.0722));
    float saturation = max(0.0, WhalePostAmount);
    color.rgb = lerp(float3(luminance, luminance, luminance), color.rgb, saturation);
    return color;
}
)HLSL";
}

std::string BlurBody(bool horizontal) {
    const char* axis = horizontal ? "float2(WhalePostTexelSize.x, 0.0)" : "float2(0.0, WhalePostTexelSize.y)";
    std::string body = R"HLSL(
float4 WhalePostProcessMain(WhaleVertexOutput input) : SV_Target
{
    float2 stepUv = )HLSL";
    body += axis;
    body += R"HLSL( * max(1.0, WhalePostRadius * 6.0);
    float4 color = WhaleInputTexture.Sample(WhaleLinearSampler, input.uv) * 0.227027;
    color += WhaleInputTexture.Sample(WhaleLinearSampler, input.uv + stepUv * 1.384615) * 0.316216;
    color += WhaleInputTexture.Sample(WhaleLinearSampler, input.uv - stepUv * 1.384615) * 0.316216;
    color += WhaleInputTexture.Sample(WhaleLinearSampler, input.uv + stepUv * 3.230769) * 0.070270;
    color += WhaleInputTexture.Sample(WhaleLinearSampler, input.uv - stepUv * 3.230769) * 0.070270;
    return color;
}
)HLSL";
    return body;
}

std::string BloomThresholdBody() {
    return R"HLSL(
float4 WhalePostProcessMain(WhaleVertexOutput input) : SV_Target
{
    float4 color = WhaleInputTexture.Sample(WhaleLinearSampler, input.uv);
    float luminance = dot(color.rgb, float3(0.2126, 0.7152, 0.0722));
    float threshold = saturate(WhalePostRadius);
    float knee = max(WhalePostSoftness, 0.0001);
    float contribution = smoothstep(threshold - knee, threshold + knee, luminance);
    return float4(color.rgb * contribution * WhalePostAmount, color.a * contribution);
}
)HLSL";
}

std::string BloomCombineBody() {
    return R"HLSL(
float4 WhalePostProcessMain(WhaleVertexOutput input) : SV_Target
{
    float4 bloom = WhaleInputTexture.Sample(WhaleLinearSampler, input.uv);
    float4 scene = WhalePostAuxTexture.Sample(WhaleLinearSampler, input.uv);
    scene.rgb += bloom.rgb * max(0.0, WhalePostAmount);
    return scene;
}
)HLSL";
}

std::string GodRaysBody() {
    return R"HLSL(
float4 WhalePostProcessMain(WhaleVertexOutput input) : SV_Target
{
    float4 base = WhaleInputTexture.Sample(WhaleLinearSampler, input.uv);
    float2 lightPos = float2(0.5, 0.25);
    float2 delta = (input.uv - lightPos) * (clamp(WhalePostRadius, 0.1, 1.5) / 12.0);
    float2 sampleUv = input.uv;
    float illumDecay = 1.0;
    float decay = 0.92;
    float threshold = clamp(WhalePostSoftness, 0.0, 0.95);
    float3 accum = float3(0.0, 0.0, 0.0);
    [unroll]
    for (int i = 0; i < 12; ++i)
    {
        sampleUv -= delta;
        float3 s = WhaleInputTexture.Sample(WhaleLinearSampler, saturate(sampleUv)).rgb;
        float luma = dot(s, float3(0.2126, 0.7152, 0.0722));
        float weight = smoothstep(threshold, 1.0, luma);
        accum += s * weight * illumDecay;
        illumDecay *= decay;
    }
    base.rgb += (accum / 12.0) * max(0.0, WhalePostAmount);
    return base;
}
)HLSL";
}

std::string ChromaticAberrationBody() {
    return R"HLSL(
float4 WhalePostProcessMain(WhaleVertexOutput input) : SV_Target
{
    float2 fromCenter = input.uv - float2(0.5, 0.5);
    float radialScale = max(0.0, WhalePostAmount) * 0.03 * (0.2 + max(0.0, WhalePostRadius));
    float2 offset = fromCenter * radialScale;
    float r = WhaleInputTexture.Sample(WhaleLinearSampler, saturate(input.uv + offset)).r;
    float4 center = WhaleInputTexture.Sample(WhaleLinearSampler, input.uv);
    float b = WhaleInputTexture.Sample(WhaleLinearSampler, saturate(input.uv - offset)).b;
    return float4(r, center.g, b, center.a);
}
)HLSL";
}

std::string GlitchBody() {
    return R"HLSL(
float WhaleGlitchHash(float n)
{
    return frac(sin(n * 127.1 + 311.7) * 43758.5453123);
}

float4 WhalePostProcessMain(WhaleVertexOutput input) : SV_Target
{
    float bands = max(4.0, floor(WhalePostRadius * 48.0));
    float cadence = max(1.0, floor(WhalePostSoftness * 24.0 + 4.0));
    float tBucket = floor(WhalePostTime * cadence);
    float row = floor(input.uv.y * bands);
    float h = WhaleGlitchHash(row + tBucket * 17.0);
    float trigger = step(0.65, h);
    float shift = (WhaleGlitchHash(row * 3.7 + tBucket) - 0.5) * 0.12 * max(0.0, WhalePostAmount) * trigger;
    float2 shiftedUv = saturate(float2(input.uv.x + shift, input.uv.y));
    float rgbSplit = abs(shift) * 0.5;
    float r = WhaleInputTexture.Sample(WhaleLinearSampler, saturate(shiftedUv + float2(rgbSplit, 0.0))).r;
    float4 g = WhaleInputTexture.Sample(WhaleLinearSampler, shiftedUv);
    float b = WhaleInputTexture.Sample(WhaleLinearSampler, saturate(shiftedUv - float2(rgbSplit, 0.0))).b;
    return float4(r, g.g, b, g.a);
}
)HLSL";
}

std::string DepthOfFieldBody() {
    return R"HLSL(
float4 WhalePostProcessMain(WhaleVertexOutput input) : SV_Target
{
    float2 p = input.uv * 2.0 - 1.0;
    float dist = length(p);
    float coc = smoothstep(WhalePostRadius, WhalePostRadius + max(WhalePostSoftness, 0.05), dist);
    float blurPx = coc * max(0.0, WhalePostAmount) * 6.0;
    float2 stepUv = WhalePostTexelSize * blurPx;
    float4 sum = WhaleInputTexture.Sample(WhaleLinearSampler, input.uv);
    sum += WhaleInputTexture.Sample(WhaleLinearSampler, saturate(input.uv + float2( stepUv.x,  0.0)));
    sum += WhaleInputTexture.Sample(WhaleLinearSampler, saturate(input.uv + float2(-stepUv.x,  0.0)));
    sum += WhaleInputTexture.Sample(WhaleLinearSampler, saturate(input.uv + float2( 0.0,  stepUv.y)));
    sum += WhaleInputTexture.Sample(WhaleLinearSampler, saturate(input.uv + float2( 0.0, -stepUv.y)));
    sum += WhaleInputTexture.Sample(WhaleLinearSampler, saturate(input.uv + float2( stepUv.x,  stepUv.y) * 0.7071));
    sum += WhaleInputTexture.Sample(WhaleLinearSampler, saturate(input.uv + float2(-stepUv.x,  stepUv.y) * 0.7071));
    sum += WhaleInputTexture.Sample(WhaleLinearSampler, saturate(input.uv + float2( stepUv.x, -stepUv.y) * 0.7071));
    sum += WhaleInputTexture.Sample(WhaleLinearSampler, saturate(input.uv + float2(-stepUv.x, -stepUv.y) * 0.7071));
    return sum / 9.0;
}
)HLSL";
}

std::string ColorGradingBody() {
    return R"HLSL(
float4 WhalePostProcessMain(WhaleVertexOutput input) : SV_Target
{
    float4 color = WhaleInputTexture.Sample(WhaleLinearSampler, input.uv);
    float contrast = max(0.0, WhalePostAmount);
    float warmth = (WhalePostRadius - 0.5) * 0.5;
    float tint = (WhalePostSoftness - 0.5) * 0.4;
    float3 graded = (color.rgb - 0.5) * contrast + 0.5;
    graded.r *= (1.0 + warmth);
    graded.g *= (1.0 + tint);
    graded.b *= (1.0 - warmth);
    return float4(saturate(graded), color.a);
}
)HLSL";
}

} // namespace

std::string WhalePostProcessShaderLibrary::PixelShaderSource(PostProcessEffectKind effect) {
    auto source = Header();
    switch (effect) {
    case PostProcessEffectKind::Copy:
        source += CopyBody();
        break;
    case PostProcessEffectKind::Vignette:
        source += VignetteBody();
        break;
    case PostProcessEffectKind::Noise:
        source += NoiseBody();
        break;
    case PostProcessEffectKind::ColorMatrix:
        source += ColorMatrixBody();
        break;
    case PostProcessEffectKind::BlurHorizontal:
        source += BlurBody(true);
        break;
    case PostProcessEffectKind::BlurVertical:
        source += BlurBody(false);
        break;
    case PostProcessEffectKind::BloomThreshold:
        source += BloomThresholdBody();
        break;
    case PostProcessEffectKind::BloomCombine:
        source += BloomCombineBody();
        break;
    case PostProcessEffectKind::GodRays:
        source += GodRaysBody();
        break;
    case PostProcessEffectKind::ChromaticAberration:
        source += ChromaticAberrationBody();
        break;
    case PostProcessEffectKind::Glitch:
        source += GlitchBody();
        break;
    case PostProcessEffectKind::DepthOfField:
        source += DepthOfFieldBody();
        break;
    case PostProcessEffectKind::ColorGrading:
        source += ColorGradingBody();
        break;
    }
    return source;
}

std::string_view WhalePostProcessShaderLibrary::EffectKey(PostProcessEffectKind effect) noexcept {
    switch (effect) {
    case PostProcessEffectKind::Copy: return "copy";
    case PostProcessEffectKind::Vignette: return "vignette";
    case PostProcessEffectKind::Noise: return "noise";
    case PostProcessEffectKind::ColorMatrix: return "colorMatrix";
    case PostProcessEffectKind::BlurHorizontal: return "blurHorizontal";
    case PostProcessEffectKind::BlurVertical: return "blurVertical";
    case PostProcessEffectKind::BloomThreshold: return "bloomThreshold";
    case PostProcessEffectKind::BloomCombine: return "bloomCombine";
    case PostProcessEffectKind::GodRays: return "godRays";
    case PostProcessEffectKind::ChromaticAberration: return "chromaticAberration";
    case PostProcessEffectKind::Glitch: return "glitch";
    case PostProcessEffectKind::DepthOfField: return "depthOfField";
    case PostProcessEffectKind::ColorGrading: return "colorGrading";
    }
    return "copy";
}

bool WhalePostProcessShaderLibrary::ParseEffectKey(
    std::string_view key,
    PostProcessEffectKind* effect) noexcept {
    if (!effect) return false;
    if (key == "copy") *effect = PostProcessEffectKind::Copy;
    else if (key == "vignette") *effect = PostProcessEffectKind::Vignette;
    else if (key == "noise") *effect = PostProcessEffectKind::Noise;
    else if (key == "colorMatrix") *effect = PostProcessEffectKind::ColorMatrix;
    else if (key == "blurHorizontal") *effect = PostProcessEffectKind::BlurHorizontal;
    else if (key == "blurVertical") *effect = PostProcessEffectKind::BlurVertical;
    else if (key == "bloomThreshold") *effect = PostProcessEffectKind::BloomThreshold;
    else if (key == "bloomCombine") *effect = PostProcessEffectKind::BloomCombine;
    else if (key == "godRays") *effect = PostProcessEffectKind::GodRays;
    else if (key == "chromaticAberration") *effect = PostProcessEffectKind::ChromaticAberration;
    else if (key == "glitch") *effect = PostProcessEffectKind::Glitch;
    else if (key == "depthOfField") *effect = PostProcessEffectKind::DepthOfField;
    else if (key == "colorGrading") *effect = PostProcessEffectKind::ColorGrading;
    else return false;
    return true;
}

WhalePostProcessConstants WhalePostProcessShaderLibrary::MakeConstants(
    const PostProcessDefinition& definition,
    unsigned width,
    unsigned height,
    float timeSeconds) noexcept {
    WhalePostProcessConstants constants;
    constants.amount = static_cast<float>(definition.amount);
    constants.radius = static_cast<float>(definition.radius);
    constants.softness = static_cast<float>(definition.softness);
    constants.time = std::isfinite(timeSeconds) ? timeSeconds : 0.0f;
    constants.texelSize[0] = 1.0f / static_cast<float>(std::max(1u, width));
    constants.texelSize[1] = 1.0f / static_cast<float>(std::max(1u, height));
    return constants;
}

bool WhalePostProcessShaderLibrary::SelfTest() {
    constexpr PostProcessEffectKind effects[] = {
        PostProcessEffectKind::Copy,
        PostProcessEffectKind::Vignette,
        PostProcessEffectKind::Noise,
        PostProcessEffectKind::ColorMatrix,
        PostProcessEffectKind::BlurHorizontal,
        PostProcessEffectKind::BlurVertical,
        PostProcessEffectKind::BloomThreshold,
        PostProcessEffectKind::BloomCombine,
        PostProcessEffectKind::GodRays,
        PostProcessEffectKind::ChromaticAberration,
        PostProcessEffectKind::Glitch,
        PostProcessEffectKind::DepthOfField,
        PostProcessEffectKind::ColorGrading,
    };

    for (const auto effect : effects) {
        const auto key = EffectKey(effect);
        PostProcessEffectKind roundTrip{};
        if (key.empty() || !ParseEffectKey(key, &roundTrip) || roundTrip != effect) return false;
        const auto source = PixelShaderSource(effect);
        if (source.find("cbuffer WhalePostProcess : register(b3)") == std::string::npos) return false;
        if (source.find(std::string(kEntryPoint)) == std::string::npos) return false;
    }

    const auto combineSource = PixelShaderSource(PostProcessEffectKind::BloomCombine);
    if (combineSource.find("WhalePostAuxTexture") == std::string::npos) return false;

    PostProcessDefinition definition;
    definition.amount = 0.8;
    definition.radius = 0.6;
    definition.softness = 0.2;
    const auto constants = MakeConstants(definition, 1920, 1080, 1.25f);
    if (constants.amount <= 0.0f || constants.texelSize[0] <= 0.0f || constants.texelSize[1] <= 0.0f) return false;

    PostProcessEffectKind invalid{};
    if (ParseEffectKey("not-an-effect", &invalid)) return false;
    return true;
}

} // namespace whaledesk::content
