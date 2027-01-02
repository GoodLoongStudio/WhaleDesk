#pragma once

// WE-D1: Pure-logic 3D math, Wavefront OBJ & glTF 2.0 (.glb) mesh parsing,
// built-in 3D primitives, 12-light packing, and Linear/Exponential fog evaluation.
// Zero Windows headers so it is verified in both Linux and MSVC pure-logic tests.

#include "whaledesk/WhaleJson.h"
#include "whaledesk/WhaleSceneModel.h"
#include "whaledesk/WhaleSceneRuntimeModel.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <locale>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace whaledesk::content {

struct Float3 {
    float x{};
    float y{};
    float z{};
};

inline Float3 Float3Add(Float3 a, Float3 b) noexcept { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Float3 Float3Sub(Float3 a, Float3 b) noexcept { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Float3 Float3Scale(Float3 a, float s) noexcept { return {a.x * s, a.y * s, a.z * s}; }
inline float Float3Dot(Float3 a, Float3 b) noexcept { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Float3 Float3Cross(Float3 a, Float3 b) noexcept {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline float Float3Length(Float3 a) noexcept { return std::sqrt(Float3Dot(a, a)); }
inline Float3 Float3Normalize(Float3 a, Float3 fallback = {0.0f, 1.0f, 0.0f}) noexcept {
    const float len = Float3Length(a);
    if (!std::isfinite(len) || len <= 1e-7f) return fallback;
    return {a.x / len, a.y / len, a.z / len};
}

// Row-major 4x4 matrix matching HLSL `row_major float4x4` with `mul(float4(v, 1), M)`.
struct Mat4RowMajor {
    float m[16]{
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    };
};

inline Mat4RowMajor Mat4Identity() noexcept { return Mat4RowMajor{}; }

inline Mat4RowMajor Mat4Multiply(const Mat4RowMajor& a, const Mat4RowMajor& b) noexcept {
    Mat4RowMajor out{};
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k) sum += a.m[r * 4 + k] * b.m[k * 4 + c];
            out.m[r * 4 + c] = sum;
        }
    }
    return out;
}

inline Float3 Mat4TransformPoint(const Mat4RowMajor& a, Float3 p) noexcept {
    const float x = p.x * a.m[0] + p.y * a.m[4] + p.z * a.m[8] + a.m[12];
    const float y = p.x * a.m[1] + p.y * a.m[5] + p.z * a.m[9] + a.m[13];
    const float z = p.x * a.m[2] + p.y * a.m[6] + p.z * a.m[10] + a.m[14];
    const float w = p.x * a.m[3] + p.y * a.m[7] + p.z * a.m[11] + a.m[15];
    if (std::fabs(w) > 1e-7f) return {x / w, y / w, z / w};
    return {x, y, z};
}

inline Mat4RowMajor Mat4Translation(Float3 t) noexcept {
    Mat4RowMajor out = Mat4Identity();
    out.m[12] = t.x;
    out.m[13] = t.y;
    out.m[14] = t.z;
    return out;
}

inline Mat4RowMajor Mat4Scale(Float3 s) noexcept {
    Mat4RowMajor out{};
    out.m[0] = s.x;
    out.m[5] = s.y;
    out.m[10] = s.z;
    out.m[15] = 1.0f;
    return out;
}

inline Mat4RowMajor Mat4RotationEulerDegrees(Float3 deg) noexcept {
    constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;
    const float rx = deg.x * kDegToRad;
    const float ry = deg.y * kDegToRad;
    const float rz = deg.z * kDegToRad;

    Mat4RowMajor mx = Mat4Identity();
    mx.m[5] = std::cos(rx);  mx.m[6] = std::sin(rx);
    mx.m[9] = -std::sin(rx); mx.m[10] = std::cos(rx);

    Mat4RowMajor my = Mat4Identity();
    my.m[0] = std::cos(ry); my.m[2] = -std::sin(ry);
    my.m[8] = std::sin(ry); my.m[10] = std::cos(ry);

    Mat4RowMajor mz = Mat4Identity();
    mz.m[0] = std::cos(rz);  mz.m[1] = std::sin(rz);
    mz.m[4] = -std::sin(rz); mz.m[5] = std::cos(rz);

    return Mat4Multiply(Mat4Multiply(mx, my), mz);
}

struct Float4 {
    float x{};
    float y{};
    float z{};
    float w{1.0f};
};

inline Float4 QuatNormalize(Float4 q) noexcept {
    if (!std::isfinite(q.x) || !std::isfinite(q.y) || !std::isfinite(q.z) || !std::isfinite(q.w)) {
        return {0.0f, 0.0f, 0.0f, 1.0f};
    }
    const float len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (!std::isfinite(len) || len <= 1e-7f) return {0.0f, 0.0f, 0.0f, 1.0f};
    return {q.x / len, q.y / len, q.z / len, q.w / len};
}

inline Float4 QuatSlerp(Float4 a, Float4 b, float t) noexcept {
    a = QuatNormalize(a);
    b = QuatNormalize(b);
    t = std::clamp(t, 0.0f, 1.0f);
    float dot = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    if (dot < 0.0f) {
        dot = -dot;
        b = {-b.x, -b.y, -b.z, -b.w};
    }
    if (dot > 0.9995f) {
        return QuatNormalize({
            a.x + (b.x - a.x) * t,
            a.y + (b.y - a.y) * t,
            a.z + (b.z - a.z) * t,
            a.w + (b.w - a.w) * t,
        });
    }
    const float theta0 = std::acos(std::clamp(dot, -1.0f, 1.0f));
    const float theta = theta0 * t;
    const float sinTheta0 = std::sin(theta0);
    if (std::fabs(sinTheta0) <= 1e-6f) return a;
    const float sinTheta = std::sin(theta);
    const float s0 = std::cos(theta) - dot * sinTheta / sinTheta0;
    const float s1 = sinTheta / sinTheta0;
    return QuatNormalize({
        s0 * a.x + s1 * b.x,
        s0 * a.y + s1 * b.y,
        s0 * a.z + s1 * b.z,
        s0 * a.w + s1 * b.w,
    });
}

// Unit quaternion (x, y, z, w) -> row-vector rotation matrix (transpose of glTF column-vector form).
inline Mat4RowMajor Mat4FromQuaternion(Float4 q) noexcept {
    q = QuatNormalize(q);
    const float xx = q.x * q.x;
    const float yy = q.y * q.y;
    const float zz = q.z * q.z;
    const float xy = q.x * q.y;
    const float xz = q.x * q.z;
    const float yz = q.y * q.z;
    const float wx = q.w * q.x;
    const float wy = q.w * q.y;
    const float wz = q.w * q.z;

    Mat4RowMajor out = Mat4Identity();
    out.m[0] = 1.0f - 2.0f * (yy + zz);
    out.m[1] = 2.0f * (xy + wz);
    out.m[2] = 2.0f * (xz - wy);
    out.m[3] = 0.0f;

    out.m[4] = 2.0f * (xy - wz);
    out.m[5] = 1.0f - 2.0f * (xx + zz);
    out.m[6] = 2.0f * (yz + wx);
    out.m[7] = 0.0f;

    out.m[8] = 2.0f * (xz + wy);
    out.m[9] = 2.0f * (yz - wx);
    out.m[10] = 1.0f - 2.0f * (xx + yy);
    out.m[11] = 0.0f;

    out.m[12] = 0.0f;
    out.m[13] = 0.0f;
    out.m[14] = 0.0f;
    out.m[15] = 1.0f;
    return out;
}

inline Mat4RowMajor Mat4FromTRS(Float3 t, Float4 q, Float3 s) noexcept {
    return Mat4Multiply(Mat4Multiply(Mat4Scale(s), Mat4FromQuaternion(q)), Mat4Translation(t));
}

inline Float3 Mat4TransformVector(const Mat4RowMajor& a, Float3 v) noexcept {
    return {
        v.x * a.m[0] + v.y * a.m[4] + v.z * a.m[8],
        v.x * a.m[1] + v.y * a.m[5] + v.z * a.m[9],
        v.x * a.m[2] + v.y * a.m[6] + v.z * a.m[10],
    };
}

inline bool Mat4IsFinite(const Mat4RowMajor& a) noexcept {
    for (float v : a.m) {
        if (!std::isfinite(v)) return false;
    }
    return true;
}

inline Mat4RowMajor Mat4Inverse(const Mat4RowMajor& src) noexcept {
    double a[4][8]{};
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            a[r][c] = static_cast<double>(src.m[r * 4 + c]);
            a[r][c + 4] = (r == c) ? 1.0 : 0.0;
        }
    }
    for (int col = 0; col < 4; ++col) {
        int pivot = col;
        double maxAbs = std::fabs(a[col][col]);
        for (int r = col + 1; r < 4; ++r) {
            const double val = std::fabs(a[r][col]);
            if (val > maxAbs) {
                maxAbs = val;
                pivot = r;
            }
        }
        if (!std::isfinite(maxAbs) || maxAbs <= 1e-10) return Mat4Identity();
        if (pivot != col) {
            for (int c = 0; c < 8; ++c) std::swap(a[col][c], a[pivot][c]);
        }
        const double invDiag = 1.0 / a[col][col];
        for (int c = 0; c < 8; ++c) a[col][c] *= invDiag;
        for (int r = 0; r < 4; ++r) {
            if (r == col) continue;
            const double factor = a[r][col];
            for (int c = 0; c < 8; ++c) a[r][c] -= factor * a[col][c];
        }
    }
    Mat4RowMajor out{};
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            out.m[r * 4 + c] = static_cast<float>(a[r][c + 4]);
        }
    }
    return Mat4IsFinite(out) ? out : Mat4Identity();
}

inline Mat4RowMajor Mat4TRS(Float3 pos, Float3 rotDeg, Float3 scale) noexcept {
    return Mat4Multiply(Mat4Multiply(Mat4Scale(scale), Mat4RotationEulerDegrees(rotDeg)), Mat4Translation(pos));
}

inline Mat4RowMajor Mat4LookAtLH(Float3 eye, Float3 target, Float3 up = {0.0f, 1.0f, 0.0f}) noexcept {
    const Float3 zAxis = Float3Normalize(Float3Sub(target, eye), {0.0f, 0.0f, 1.0f});
    Float3 xAxis = Float3Cross(up, zAxis);
    if (Float3Length(xAxis) <= 1e-5f) xAxis = Float3Cross({0.0f, 0.0f, 1.0f}, zAxis);
    xAxis = Float3Normalize(xAxis, {1.0f, 0.0f, 0.0f});
    const Float3 yAxis = Float3Cross(zAxis, xAxis);

    Mat4RowMajor out = Mat4Identity();
    out.m[0] = xAxis.x; out.m[1] = yAxis.x; out.m[2] = zAxis.x; out.m[3] = 0.0f;
    out.m[4] = xAxis.y; out.m[5] = yAxis.y; out.m[6] = zAxis.y; out.m[7] = 0.0f;
    out.m[8] = xAxis.z; out.m[9] = yAxis.z; out.m[10] = zAxis.z; out.m[11] = 0.0f;
    out.m[12] = -Float3Dot(xAxis, eye);
    out.m[13] = -Float3Dot(yAxis, eye);
    out.m[14] = -Float3Dot(zAxis, eye);
    out.m[15] = 1.0f;
    return out;
}

inline Mat4RowMajor Mat4PerspectiveFovLH(float fovDegrees, float aspect, float nearZ, float farZ) noexcept {
    constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;
    const float clampedFov = std::clamp(fovDegrees, 10.0f, 140.0f) * kDegToRad;
    const float safeAspect = (std::isfinite(aspect) && aspect > 0.01f) ? aspect : 1.0f;
    const float nz = std::max(0.01f, nearZ);
    const float fz = std::max(nz + 0.1f, farZ);
    const float yScale = 1.0f / std::tan(clampedFov * 0.5f);
    const float xScale = yScale / safeAspect;

    Mat4RowMajor out{};
    out.m[0] = xScale;
    out.m[5] = yScale;
    out.m[10] = fz / (fz - nz);
    out.m[11] = 1.0f;
    out.m[14] = (-nz * fz) / (fz - nz);
    out.m[15] = 0.0f;
    return out;
}

inline Mat4RowMajor Mat4OrthographicLH(float viewWidth, float viewHeight, float nearZ, float farZ) noexcept {
    const float w = std::max(0.01f, viewWidth);
    const float h = std::max(0.01f, viewHeight);
    const float nz = std::max(0.01f, nearZ);
    const float fz = std::max(nz + 0.1f, farZ);
    Mat4RowMajor out{};
    out.m[0] = 2.0f / w;
    out.m[5] = 2.0f / h;
    out.m[10] = 1.0f / (fz - nz);
    out.m[14] = -nz / (fz - nz);
    out.m[15] = 1.0f;
    return out;
}

inline constexpr std::size_t kMaxSkinBones3D = 256u;

struct MeshVertex3D {
    float pos[3]{};
    float normal[3]{0.0f, 1.0f, 0.0f};
    float uv[2]{};
    std::uint32_t joints[4]{0u, 0u, 0u, 0u};
    float weights[4]{1.0f, 0.0f, 0.0f, 0.0f};
};
static_assert(sizeof(MeshVertex3D) == 64u);
static_assert(offsetof(MeshVertex3D, pos) == 0u);
static_assert(offsetof(MeshVertex3D, normal) == 12u);
static_assert(offsetof(MeshVertex3D, uv) == 24u);
static_assert(offsetof(MeshVertex3D, joints) == 32u);
static_assert(offsetof(MeshVertex3D, weights) == 48u);

enum class GlbAnimInterpolation { Linear, Step, CubicSpline };
enum class GlbAnimTargetPath { Translation, Rotation, Scale };

struct GlbAnimSampler3D {
    GlbAnimInterpolation interpolation{GlbAnimInterpolation::Linear};
    std::vector<float> times;
    std::vector<float> values;
    std::uint32_t components{3u};
};

struct GlbAnimChannel3D {
    int targetNode{-1};
    GlbAnimTargetPath path{GlbAnimTargetPath::Translation};
    int samplerIndex{-1};
};

struct GlbAnimationClip3D {
    std::string name;
    float duration{0.0f};
    std::vector<GlbAnimSampler3D> samplers;
    std::vector<GlbAnimChannel3D> channels;
};

struct GlbNode3D {
    std::string name;
    int parent{-1};
    std::vector<int> children;
    bool hasMatrix{false};
    Mat4RowMajor matrix{};
    Float3 translation{0.0f, 0.0f, 0.0f};
    Float4 rotation{0.0f, 0.0f, 0.0f, 1.0f};
    Float3 scale{1.0f, 1.0f, 1.0f};
    int meshIndex{-1};
    int skinIndex{-1};
};

struct GlbSkeleton3D {
    std::vector<GlbNode3D> nodes;
    std::vector<int> jointNodes;
    std::vector<Mat4RowMajor> inverseBindMatrices;
    int meshNodeIndex{-1};
    std::vector<GlbAnimationClip3D> animations;

    bool Valid() const noexcept { return !jointNodes.empty() && !nodes.empty(); }
};

struct LoadedMesh3D {
    std::vector<MeshVertex3D> vertices;
    std::vector<std::uint32_t> indices;
    GlbSkeleton3D skeleton;
    bool hasSkin{false};

    bool Valid() const noexcept { return !vertices.empty() && indices.size() >= 3 && (indices.size() % 3) == 0; }
    bool HasSkin() const noexcept { return hasSkin && skeleton.Valid(); }
};

inline bool IsSupportedMeshExtension(std::wstring_view path) noexcept {
    const auto dot = path.find_last_of(L'.');
    if (dot == std::wstring_view::npos) return false;
    std::wstring ext(path.substr(dot));
    for (wchar_t& ch : ext) ch = static_cast<wchar_t>(std::towlower(ch));
    return ext == L".obj" || ext == L".fbx" || ext == L".gltf" || ext == L".glb" || ext == L".vrm";
}

inline void ComputeFlatNormalsIfMissing(LoadedMesh3D& mesh) noexcept {
    for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        auto& v0 = mesh.vertices[mesh.indices[i]];
        auto& v1 = mesh.vertices[mesh.indices[i + 1]];
        auto& v2 = mesh.vertices[mesh.indices[i + 2]];
        const Float3 p0{v0.pos[0], v0.pos[1], v0.pos[2]};
        const Float3 p1{v1.pos[0], v1.pos[1], v1.pos[2]};
        const Float3 p2{v2.pos[0], v2.pos[1], v2.pos[2]};
        const Float3 n = Float3Normalize(Float3Cross(Float3Sub(p1, p0), Float3Sub(p2, p0)));
        for (auto* v : {&v0, &v1, &v2}) {
            v->normal[0] = n.x;
            v->normal[1] = n.y;
            v->normal[2] = n.z;
        }
    }
}

inline LoadedMesh3D BuildPrimitiveCubeMesh(float halfExtent = 0.5f) {
    LoadedMesh3D mesh;
    const float h = halfExtent;
    struct Face { float n[3]; float p[4][3]; };
    const Face faces[6] = {
        {{0, 0, -1}, {{-h, -h, -h}, {-h, h, -h}, {h, h, -h}, {h, -h, -h}}},
        {{0, 0, 1},  {{h, -h, h}, {h, h, h}, {-h, h, h}, {-h, -h, h}}},
        {{-1, 0, 0}, {{-h, -h, h}, {-h, h, h}, {-h, h, -h}, {-h, -h, -h}}},
        {{1, 0, 0},  {{h, -h, -h}, {h, h, -h}, {h, h, h}, {h, -h, h}}},
        {{0, 1, 0},  {{-h, h, -h}, {-h, h, h}, {h, h, h}, {h, h, -h}}},
        {{0, -1, 0}, {{-h, -h, h}, {-h, -h, -h}, {h, -h, -h}, {h, -h, h}}},
    };
    const float uvs[4][2] = {{0, 1}, {0, 0}, {1, 0}, {1, 1}};
    for (const auto& f : faces) {
        const auto base = static_cast<std::uint32_t>(mesh.vertices.size());
        for (int i = 0; i < 4; ++i) {
            MeshVertex3D v{};
            v.pos[0] = f.p[i][0]; v.pos[1] = f.p[i][1]; v.pos[2] = f.p[i][2];
            v.normal[0] = f.n[0]; v.normal[1] = f.n[1]; v.normal[2] = f.n[2];
            v.uv[0] = uvs[i][0]; v.uv[1] = uvs[i][1];
            mesh.vertices.push_back(v);
        }
        mesh.indices.push_back(base + 0);
        mesh.indices.push_back(base + 1);
        mesh.indices.push_back(base + 2);
        mesh.indices.push_back(base + 0);
        mesh.indices.push_back(base + 2);
        mesh.indices.push_back(base + 3);
    }
    return mesh;
}

inline LoadedMesh3D BuildPrimitivePlaneMesh(float halfExtent = 1.0f) {
    LoadedMesh3D mesh;
    const float h = halfExtent;
    const float corners[4][3] = {
        {-h, 0.0f, -h},
        {-h, 0.0f,  h},
        { h, 0.0f,  h},
        { h, 0.0f, -h},
    };
    const float uvs[4][2] = {{0.0f, 1.0f}, {0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}};
    for (int i = 0; i < 4; ++i) {
        MeshVertex3D v{};
        v.pos[0] = corners[i][0];
        v.pos[1] = corners[i][1];
        v.pos[2] = corners[i][2];
        v.normal[0] = 0.0f;
        v.normal[1] = 1.0f;
        v.normal[2] = 0.0f;
        v.uv[0] = uvs[i][0];
        v.uv[1] = uvs[i][1];
        mesh.vertices.push_back(v);
    }
    mesh.indices = {0, 1, 2, 0, 2, 3};
    return mesh;
}

inline LoadedMesh3D BuildPrimitiveSphereMesh(int rings = 12, int segments = 20, float radius = 0.5f) {
    LoadedMesh3D mesh;
    rings = std::clamp(rings, 4, 48);
    segments = std::clamp(segments, 6, 64);
    constexpr float kPi = 3.14159265358979323846f;
    for (int r = 0; r <= rings; ++r) {
        const float v = static_cast<float>(r) / static_cast<float>(rings);
        const float phi = v * kPi;
        for (int s = 0; s <= segments; ++s) {
            const float u = static_cast<float>(s) / static_cast<float>(segments);
            const float theta = u * 2.0f * kPi;
            const float nx = std::sin(phi) * std::cos(theta);
            const float ny = std::cos(phi);
            const float nz = std::sin(phi) * std::sin(theta);
            MeshVertex3D vert{};
            vert.pos[0] = nx * radius;
            vert.pos[1] = ny * radius;
            vert.pos[2] = nz * radius;
            vert.normal[0] = nx;
            vert.normal[1] = ny;
            vert.normal[2] = nz;
            vert.uv[0] = u;
            vert.uv[1] = v;
            mesh.vertices.push_back(vert);
        }
    }
    const int stride = segments + 1;
    for (int r = 0; r < rings; ++r) {
        for (int s = 0; s < segments; ++s) {
            const auto i0 = static_cast<std::uint32_t>(r * stride + s);
            const auto i1 = static_cast<std::uint32_t>((r + 1) * stride + s);
            const auto i2 = static_cast<std::uint32_t>((r + 1) * stride + (s + 1));
            const auto i3 = static_cast<std::uint32_t>(r * stride + (s + 1));
            mesh.indices.push_back(i0); mesh.indices.push_back(i2); mesh.indices.push_back(i1);
            mesh.indices.push_back(i0); mesh.indices.push_back(i3); mesh.indices.push_back(i2);
        }
    }
    return mesh;
}

// Self-contained Wavefront .obj parser (positions, UVs, normals, fan-triangulated faces).
inline bool ParseObjMesh(std::string_view objText, LoadedMesh3D* out) {
    if (!out || objText.empty()) return false;
    out->vertices.clear();
    out->indices.clear();
    out->skeleton = {};
    out->hasSkin = false;

    std::vector<Float3> positions;
    std::vector<Float3> normals;
    std::vector<std::array<float, 2>> uvs;
    bool hasAnyNormal = false;

    auto resolveIndex = [](int raw, std::size_t count) -> int {
        if (raw > 0) return raw - 1;
        if (raw < 0) return static_cast<int>(count) + raw;
        return -1;
    };

    std::istringstream stream{std::string(objText)};
    stream.imbue(std::locale::classic());
    std::string line;
    while (std::getline(stream, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream ls(line);
        ls.imbue(std::locale::classic());
        std::string tag;
        if (!(ls >> tag)) continue;
        if (tag == "v") {
            Float3 p{};
            if (ls >> p.x >> p.y >> p.z) positions.push_back(p);
        } else if (tag == "vn") {
            Float3 n{};
            if (ls >> n.x >> n.y >> n.z) normals.push_back(Float3Normalize(n));
        } else if (tag == "vt") {
            float u = 0.0f, v = 0.0f;
            if (ls >> u >> v) uvs.push_back({u, 1.0f - v});
        } else if (tag == "f") {
            std::vector<std::uint32_t> faceVerts;
            std::string tok;
            while (ls >> tok) {
                int vi = 0, ti = 0, ni = 0;
                const auto s1 = tok.find('/');
                if (s1 == std::string::npos) {
                    vi = std::atoi(tok.c_str());
                } else {
                    vi = std::atoi(tok.substr(0, s1).c_str());
                    const auto s2 = tok.find('/', s1 + 1);
                    if (s2 == std::string::npos) {
                        ti = std::atoi(tok.substr(s1 + 1).c_str());
                    } else {
                        if (s2 > s1 + 1) ti = std::atoi(tok.substr(s1 + 1, s2 - s1 - 1).c_str());
                        if (s2 + 1 < tok.size()) ni = std::atoi(tok.substr(s2 + 1).c_str());
                    }
                }
                const int pi = resolveIndex(vi, positions.size());
                if (pi < 0 || static_cast<std::size_t>(pi) >= positions.size()) continue;
                MeshVertex3D vert{};
                vert.pos[0] = positions[static_cast<std::size_t>(pi)].x;
                vert.pos[1] = positions[static_cast<std::size_t>(pi)].y;
                vert.pos[2] = positions[static_cast<std::size_t>(pi)].z;
                const int uvi = resolveIndex(ti, uvs.size());
                if (uvi >= 0 && static_cast<std::size_t>(uvi) < uvs.size()) {
                    vert.uv[0] = uvs[static_cast<std::size_t>(uvi)][0];
                    vert.uv[1] = uvs[static_cast<std::size_t>(uvi)][1];
                }
                const int nmi = resolveIndex(ni, normals.size());
                if (nmi >= 0 && static_cast<std::size_t>(nmi) < normals.size()) {
                    vert.normal[0] = normals[static_cast<std::size_t>(nmi)].x;
                    vert.normal[1] = normals[static_cast<std::size_t>(nmi)].y;
                    vert.normal[2] = normals[static_cast<std::size_t>(nmi)].z;
                    hasAnyNormal = true;
                }
                faceVerts.push_back(static_cast<std::uint32_t>(out->vertices.size()));
                out->vertices.push_back(vert);
            }
            for (std::size_t k = 1; k + 1 < faceVerts.size(); ++k) {
                out->indices.push_back(faceVerts[0]);
                out->indices.push_back(faceVerts[k]);
                out->indices.push_back(faceVerts[k + 1]);
            }
        }
    }
    if (!out->Valid()) return false;
    if (!hasAnyNormal) ComputeFlatNormalsIfMissing(*out);
    return true;
}

// Self-contained glTF 2.0 binary (.glb / .vrm) parser with multi-primitive merge,
// JOINTS_0/WEIGHTS_0 skin attributes, node hierarchy, skins, and TRS animations.
namespace glb_detail {

inline bool HasRange(std::size_t total, std::size_t offset, std::size_t bytes) noexcept {
    return offset <= total && bytes <= (total - offset);
}

inline void ComputeFlatNormalsRange(
    std::vector<MeshVertex3D>& vertices,
    const std::vector<std::uint32_t>& indices,
    std::size_t startIdx,
    std::size_t count) noexcept {
    for (std::size_t i = startIdx; i + 2 < startIdx + count && i + 2 < indices.size(); i += 3) {
        auto& v0 = vertices[indices[i]];
        auto& v1 = vertices[indices[i + 1]];
        auto& v2 = vertices[indices[i + 2]];
        const Float3 p0{v0.pos[0], v0.pos[1], v0.pos[2]};
        const Float3 p1{v1.pos[0], v1.pos[1], v1.pos[2]};
        const Float3 p2{v2.pos[0], v2.pos[1], v2.pos[2]};
        const Float3 n = Float3Normalize(Float3Cross(Float3Sub(p1, p0), Float3Sub(p2, p0)));
        for (auto* v : {&v0, &v1, &v2}) {
            v->normal[0] = n.x;
            v->normal[1] = n.y;
            v->normal[2] = n.z;
        }
    }
}

inline bool ReadJsonFloatArray(const json::JsonValue* arr, float* out, std::size_t count) noexcept {
    if (!arr || arr->type != json::JsonValue::Type::Array || arr->arrVal.size() != count) return false;
    for (std::size_t i = 0; i < count; ++i) {
        if (arr->arrVal[i].type != json::JsonValue::Type::Number) return false;
        const float v = static_cast<float>(arr->arrVal[i].numVal);
        if (!std::isfinite(v)) return false;
        out[i] = v;
    }
    return true;
}

inline std::size_t ComponentByteSize(int componentType) noexcept {
    switch (componentType) {
    case 5120: // BYTE
    case 5121: // UNSIGNED_BYTE
        return 1u;
    case 5122: // SHORT
    case 5123: // UNSIGNED_SHORT
        return 2u;
    case 5125: // UNSIGNED_INT
    case 5126: // FLOAT
        return 4u;
    default:
        return 0u;
    }
}

inline std::vector<Mat4RowMajor> ComputeNodeGlobals(const std::vector<GlbNode3D>& nodes) {
    const std::size_t n = nodes.size();
    std::vector<Mat4RowMajor> globals(n, Mat4Identity());
    std::vector<std::uint8_t> state(n, 0u); // 0=unvisited, 1=visiting, 2=done

    auto evalNode = [&](auto&& self, std::size_t idx) -> const Mat4RowMajor& {
        if (state[idx] == 2u) return globals[idx];
        if (state[idx] == 1u) return globals[idx]; // cycle guard
        state[idx] = 1u;
        const auto& node = nodes[idx];
        const Mat4RowMajor local = node.hasMatrix
            ? node.matrix
            : Mat4FromTRS(node.translation, node.rotation, node.scale);
        if (node.parent >= 0 && static_cast<std::size_t>(node.parent) < n &&
            static_cast<std::size_t>(node.parent) != idx) {
            globals[idx] = Mat4Multiply(local, self(self, static_cast<std::size_t>(node.parent)));
        } else {
            globals[idx] = local;
        }
        state[idx] = 2u;
        return globals[idx];
    };

    for (std::size_t i = 0; i < n; ++i) {
        (void)evalNode(evalNode, i);
    }
    return globals;
}

inline std::size_t FindKeyframeSegment(const std::vector<float>& times, float t) noexcept {
    if (times.size() < 2u || t <= times.front()) return 0u;
    if (t >= times.back()) return times.size() - 2u;
    const auto it = std::upper_bound(times.begin(), times.end(), t);
    if (it == times.begin()) return 0u;
    const std::size_t idx = static_cast<std::size_t>((it - times.begin()) - 1);
    return std::min(idx, times.size() - 2u);
}

inline void SampleAnimationSampler(
    const GlbAnimSampler3D& sampler,
    float t,
    bool isRotation,
    float* out4) noexcept {
    const std::uint32_t comps = sampler.components;
    if (sampler.times.empty() || comps == 0u || comps > 4u) return;
    const std::size_t stride = sampler.interpolation == GlbAnimInterpolation::CubicSpline
        ? static_cast<std::size_t>(comps) * 3u
        : static_cast<std::size_t>(comps);
    if (sampler.values.size() < sampler.times.size() * stride) return;

    auto readValueAt = [&](std::size_t frame, float* dst) {
        const std::size_t valOff = sampler.interpolation == GlbAnimInterpolation::CubicSpline
            ? frame * stride + comps
            : frame * stride;
        for (std::uint32_t c = 0; c < comps; ++c) dst[c] = sampler.values[valOff + c];
    };

    if (sampler.times.size() == 1u || t <= sampler.times.front()) {
        readValueAt(0u, out4);
        if (isRotation && comps == 4u) {
            const Float4 q = QuatNormalize({out4[0], out4[1], out4[2], out4[3]});
            out4[0] = q.x; out4[1] = q.y; out4[2] = q.z; out4[3] = q.w;
        }
        return;
    }
    if (t >= sampler.times.back()) {
        readValueAt(sampler.times.size() - 1u, out4);
        if (isRotation && comps == 4u) {
            const Float4 q = QuatNormalize({out4[0], out4[1], out4[2], out4[3]});
            out4[0] = q.x; out4[1] = q.y; out4[2] = q.z; out4[3] = q.w;
        }
        return;
    }

    const std::size_t i0 = FindKeyframeSegment(sampler.times, t);
    const std::size_t i1 = i0 + 1u;
    if (sampler.interpolation == GlbAnimInterpolation::Step) {
        readValueAt(i0, out4);
        if (isRotation && comps == 4u) {
            const Float4 q = QuatNormalize({out4[0], out4[1], out4[2], out4[3]});
            out4[0] = q.x; out4[1] = q.y; out4[2] = q.z; out4[3] = q.w;
        }
        return;
    }

    const float t0 = sampler.times[i0];
    const float t1 = sampler.times[i1];
    const float dt = t1 - t0;
    const float u = (std::isfinite(dt) && dt > 1e-7f) ? std::clamp((t - t0) / dt, 0.0f, 1.0f) : 0.0f;

    if (sampler.interpolation == GlbAnimInterpolation::CubicSpline) {
        const float u2 = u * u;
        const float u3 = u2 * u;
        const float h00 = 2.0f * u3 - 3.0f * u2 + 1.0f;
        const float h10 = u3 - 2.0f * u2 + u;
        const float h01 = -2.0f * u3 + 3.0f * u2;
        const float h11 = u3 - u2;
        const std::size_t base0 = i0 * stride;
        const std::size_t base1 = i1 * stride;
        for (std::uint32_t c = 0; c < comps; ++c) {
            const float p0 = sampler.values[base0 + comps + c];
            const float m0 = sampler.values[base0 + 2u * comps + c] * dt;
            const float p1 = sampler.values[base1 + comps + c];
            const float m1 = sampler.values[base1 + c] * dt;
            out4[c] = h00 * p0 + h10 * m0 + h01 * p1 + h11 * m1;
        }
        if (isRotation && comps == 4u) {
            const Float4 q = QuatNormalize({out4[0], out4[1], out4[2], out4[3]});
            out4[0] = q.x; out4[1] = q.y; out4[2] = q.z; out4[3] = q.w;
        }
        return;
    }

    float v0[4]{};
    float v1[4]{};
    readValueAt(i0, v0);
    readValueAt(i1, v1);
    if (isRotation && comps == 4u) {
        const Float4 q = QuatSlerp(
            {v0[0], v0[1], v0[2], v0[3]},
            {v1[0], v1[1], v1[2], v1[3]},
            u);
        out4[0] = q.x; out4[1] = q.y; out4[2] = q.z; out4[3] = q.w;
    } else {
        for (std::uint32_t c = 0; c < comps; ++c) {
            out4[c] = v0[c] + (v1[c] - v0[c]) * u;
        }
    }
}

} // namespace glb_detail

inline int FindGlbAnimationClipIndex(const GlbSkeleton3D& skeleton, std::string_view clipName) noexcept {
    if (clipName.empty()) return 0;
    for (std::size_t i = 0; i < skeleton.animations.size(); ++i) {
        if (skeleton.animations[i].name == clipName) return static_cast<int>(i);
    }
    return 0;
}

inline void EvaluateGlbSkinMatrices(
    const GlbSkeleton3D& skeleton,
    float timeSeconds,
    int clipIndex,
    bool loop,
    std::vector<Mat4RowMajor>* outMatrices) {
    if (!outMatrices) return;
    outMatrices->clear();
    if (!skeleton.Valid()) return;

    const std::size_t boneCount = std::min(skeleton.jointNodes.size(), kMaxSkinBones3D);
    outMatrices->assign(boneCount, Mat4Identity());

    std::vector<GlbNode3D> poseNodes = skeleton.nodes;
    if (clipIndex >= 0 && static_cast<std::size_t>(clipIndex) < skeleton.animations.size()) {
        const auto& clip = skeleton.animations[static_cast<std::size_t>(clipIndex)];
        float sampleTime = std::isfinite(timeSeconds) ? timeSeconds : 0.0f;
        if (loop && clip.duration > 1e-6f) {
            sampleTime = std::fmod(sampleTime, clip.duration);
            if (sampleTime < 0.0f) sampleTime += clip.duration;
        } else {
            sampleTime = std::clamp(sampleTime, 0.0f, std::max(0.0f, clip.duration));
        }

        for (const auto& ch : clip.channels) {
            if (ch.targetNode < 0 || static_cast<std::size_t>(ch.targetNode) >= poseNodes.size()) continue;
            if (ch.samplerIndex < 0 || static_cast<std::size_t>(ch.samplerIndex) >= clip.samplers.size()) continue;
            const auto& sampler = clip.samplers[static_cast<std::size_t>(ch.samplerIndex)];
            if (sampler.times.empty()) continue;
            auto& node = poseNodes[static_cast<std::size_t>(ch.targetNode)];
            float vals[4]{};
            if (ch.path == GlbAnimTargetPath::Translation && sampler.components == 3u) {
                glb_detail::SampleAnimationSampler(sampler, sampleTime, false, vals);
                if (std::isfinite(vals[0]) && std::isfinite(vals[1]) && std::isfinite(vals[2])) {
                    node.hasMatrix = false;
                    node.translation = {vals[0], vals[1], vals[2]};
                }
            } else if (ch.path == GlbAnimTargetPath::Rotation && sampler.components == 4u) {
                glb_detail::SampleAnimationSampler(sampler, sampleTime, true, vals);
                node.hasMatrix = false;
                node.rotation = QuatNormalize({vals[0], vals[1], vals[2], vals[3]});
            } else if (ch.path == GlbAnimTargetPath::Scale && sampler.components == 3u) {
                glb_detail::SampleAnimationSampler(sampler, sampleTime, false, vals);
                if (std::isfinite(vals[0]) && std::isfinite(vals[1]) && std::isfinite(vals[2])) {
                    node.hasMatrix = false;
                    node.scale = {vals[0], vals[1], vals[2]};
                }
            }
        }
    }

    const std::vector<Mat4RowMajor> globals = glb_detail::ComputeNodeGlobals(poseNodes);
    const Mat4RowMajor invMeshGlobal =
        (skeleton.meshNodeIndex >= 0 && static_cast<std::size_t>(skeleton.meshNodeIndex) < globals.size())
            ? Mat4Inverse(globals[static_cast<std::size_t>(skeleton.meshNodeIndex)])
            : Mat4Identity();

    for (std::size_t i = 0; i < boneCount; ++i) {
        const int nodeIdx = skeleton.jointNodes[i];
        if (nodeIdx < 0 || static_cast<std::size_t>(nodeIdx) >= globals.size()) {
            (*outMatrices)[i] = Mat4Identity();
            continue;
        }
        const Mat4RowMajor invBind = (i < skeleton.inverseBindMatrices.size())
            ? skeleton.inverseBindMatrices[i]
            : Mat4Identity();
        const Mat4RowMajor skinMat = Mat4Multiply(
            Mat4Multiply(invBind, globals[static_cast<std::size_t>(nodeIdx)]),
            invMeshGlobal);
        (*outMatrices)[i] = Mat4IsFinite(skinMat) ? skinMat : Mat4Identity();
    }
}

inline bool ParseGlbMesh(const std::uint8_t* bytes, std::size_t size, LoadedMesh3D* out) {
    if (!bytes || size < 20 || !out) return false;
    out->vertices.clear();
    out->indices.clear();
    out->skeleton = {};
    out->hasSkin = false;

    auto readU32 = [&](std::size_t offset) -> std::uint32_t {
        std::uint32_t v = 0;
        std::memcpy(&v, bytes + offset, sizeof(v));
        return v;
    };

    const std::uint32_t magic = readU32(0);
    const std::uint32_t version = readU32(4);
    const std::uint32_t totalLen = readU32(8);
    if (magic != 0x46546C67u || version != 2u || totalLen > size) return false;

    std::string_view jsonChunk;
    const std::uint8_t* binData = nullptr;
    std::size_t binSize = 0;

    std::size_t cursor = 12;
    while (glb_detail::HasRange(totalLen, cursor, 8u)) {
        const std::uint32_t chunkLen = readU32(cursor);
        const std::uint32_t chunkType = readU32(cursor + 4);
        cursor += 8;
        if (!glb_detail::HasRange(totalLen, cursor, chunkLen)) return false;
        if (chunkType == 0x4E4F534Au) { // JSON
            jsonChunk = std::string_view(reinterpret_cast<const char*>(bytes + cursor), chunkLen);
        } else if (chunkType == 0x004E4942u) { // BIN
            binData = bytes + cursor;
            binSize = chunkLen;
        }
        cursor += chunkLen;
    }
    if (jsonChunk.empty() || !binData || binSize == 0) return false;

    json::JsonValue root;
    if (!json::ParseJsonUtf8(jsonChunk, root) || root.type != json::JsonValue::Type::Object) return false;

    struct BufView { std::size_t byteOffset{0}; std::size_t byteLength{0}; std::size_t byteStride{0}; };
    struct Accessor {
        int bufferView{-1};
        std::size_t byteOffset{0};
        int componentType{0};
        std::size_t count{0};
        std::string type;
        bool normalized{false};
    };

    std::vector<BufView> views;
    if (const auto* bvArr = root.Find("bufferViews"); bvArr && bvArr->type == json::JsonValue::Type::Array) {
        views.reserve(bvArr->arrVal.size());
        for (const auto& obj : bvArr->arrVal) {
            BufView bv;
            bv.byteOffset = static_cast<std::size_t>(std::max(0, obj.GetInt("byteOffset", 0)));
            bv.byteLength = static_cast<std::size_t>(std::max(0, obj.GetInt("byteLength", 0)));
            bv.byteStride = static_cast<std::size_t>(std::max(0, obj.GetInt("byteStride", 0)));
            views.push_back(bv);
        }
    }

    std::vector<Accessor> accessors;
    if (const auto* accArr = root.Find("accessors"); accArr && accArr->type == json::JsonValue::Type::Array) {
        accessors.reserve(accArr->arrVal.size());
        for (const auto& obj : accArr->arrVal) {
            Accessor acc;
            acc.bufferView = obj.GetInt("bufferView", -1);
            acc.byteOffset = static_cast<std::size_t>(std::max(0, obj.GetInt("byteOffset", 0)));
            acc.componentType = obj.GetInt("componentType", 0);
            acc.count = static_cast<std::size_t>(std::max(0, obj.GetInt("count", 0)));
            acc.type = obj.GetString("type", "");
            acc.normalized = obj.GetBool("normalized", false);
            accessors.push_back(std::move(acc));
        }
    }

    auto readFloatVec = [&](int accIdx, std::size_t elems, std::vector<float>& dst) -> bool {
        if (accIdx < 0 || static_cast<std::size_t>(accIdx) >= accessors.size()) return false;
        const auto& acc = accessors[static_cast<std::size_t>(accIdx)];
        if (acc.count == 0u || elems == 0u) return false;
        const std::size_t compBytes = glb_detail::ComponentByteSize(acc.componentType);
        if (compBytes == 0u) return false;
        if (acc.componentType != 5126 && acc.componentType != 5121 && acc.componentType != 5123) return false;
        if (acc.count > (std::size_t(-1) / elems)) return false;

        if (acc.bufferView < 0) {
            dst.assign(acc.count * elems, 0.0f);
            return true;
        }
        if (static_cast<std::size_t>(acc.bufferView) >= views.size()) return false;
        const auto& bv = views[static_cast<std::size_t>(acc.bufferView)];
        const std::size_t packed = elems * compBytes;
        const std::size_t stride = bv.byteStride > 0u ? bv.byteStride : packed;
        if (stride < packed || !glb_detail::HasRange(binSize, bv.byteOffset, acc.byteOffset)) return false;
        const std::size_t base = bv.byteOffset + acc.byteOffset;
        if ((acc.count - 1u) > ((binSize - base) / stride)) return false;
        const std::size_t lastOff = base + (acc.count - 1u) * stride;
        if (!glb_detail::HasRange(binSize, lastOff, packed)) return false;

        dst.resize(acc.count * elems);
        for (std::size_t i = 0; i < acc.count; ++i) {
            const std::uint8_t* ptr = binData + base + i * stride;
            float* outPtr = dst.data() + i * elems;
            if (acc.componentType == 5126) {
                std::memcpy(outPtr, ptr, elems * sizeof(float));
            } else if (acc.componentType == 5121) {
                for (std::size_t e = 0; e < elems; ++e) {
                    const float raw = static_cast<float>(ptr[e]);
                    outPtr[e] = acc.normalized ? (raw / 255.0f) : raw;
                }
            } else { // 5123 UNSIGNED_SHORT
                for (std::size_t e = 0; e < elems; ++e) {
                    std::uint16_t raw = 0;
                    std::memcpy(&raw, ptr + e * 2u, 2u);
                    outPtr[e] = acc.normalized ? (static_cast<float>(raw) / 65535.0f) : static_cast<float>(raw);
                }
            }
        }
        return true;
    };

    auto readJointsVec4 = [&](int accIdx, std::vector<std::array<std::uint32_t, 4>>& dst) -> bool {
        if (accIdx < 0 || static_cast<std::size_t>(accIdx) >= accessors.size()) return false;
        const auto& acc = accessors[static_cast<std::size_t>(accIdx)];
        if (acc.count == 0u || (acc.componentType != 5121 && acc.componentType != 5123)) return false;
        if (acc.bufferView < 0) {
            dst.assign(acc.count, std::array<std::uint32_t, 4>{0u, 0u, 0u, 0u});
            return true;
        }
        if (static_cast<std::size_t>(acc.bufferView) >= views.size()) return false;
        const auto& bv = views[static_cast<std::size_t>(acc.bufferView)];
        const std::size_t compBytes = (acc.componentType == 5121) ? 1u : 2u;
        const std::size_t packed = 4u * compBytes;
        const std::size_t stride = bv.byteStride > 0u ? bv.byteStride : packed;
        if (stride < packed || !glb_detail::HasRange(binSize, bv.byteOffset, acc.byteOffset)) return false;
        const std::size_t base = bv.byteOffset + acc.byteOffset;
        if ((acc.count - 1u) > ((binSize - base) / stride)) return false;
        const std::size_t lastOff = base + (acc.count - 1u) * stride;
        if (!glb_detail::HasRange(binSize, lastOff, packed)) return false;

        dst.resize(acc.count);
        for (std::size_t i = 0; i < acc.count; ++i) {
            const std::uint8_t* ptr = binData + base + i * stride;
            if (acc.componentType == 5121) {
                for (std::size_t e = 0; e < 4u; ++e) dst[i][e] = ptr[e];
            } else {
                for (std::size_t e = 0; e < 4u; ++e) {
                    std::uint16_t raw = 0;
                    std::memcpy(&raw, ptr + e * 2u, 2u);
                    dst[i][e] = raw;
                }
            }
        }
        return true;
    };

    auto readMat4Array = [&](int accIdx, std::vector<Mat4RowMajor>& dst) -> bool {
        std::vector<float> flat;
        if (!readFloatVec(accIdx, 16u, flat)) return false;
        const std::size_t count = flat.size() / 16u;
        dst.resize(count);
        for (std::size_t i = 0; i < count; ++i) {
            // glTF MAT4 column-major layout is identical in memory to row-vector Mat4RowMajor.
            std::memcpy(dst[i].m, flat.data() + i * 16u, 16u * sizeof(float));
            if (!Mat4IsFinite(dst[i])) dst[i] = Mat4Identity();
        }
        return true;
    };

    auto readPrimitiveIndices = [&](
        int accIdx,
        std::size_t vCount,
        int mode,
        std::vector<std::uint32_t>& outLocal) -> bool {
        std::vector<std::uint32_t> raw;
        if (accIdx >= 0 && static_cast<std::size_t>(accIdx) < accessors.size()) {
            const auto& acc = accessors[static_cast<std::size_t>(accIdx)];
            if (acc.bufferView < 0 || static_cast<std::size_t>(acc.bufferView) >= views.size()) return false;
            const auto& bv = views[static_cast<std::size_t>(acc.bufferView)];
            if (!glb_detail::HasRange(binSize, bv.byteOffset, acc.byteOffset)) return false;
            const std::size_t base = bv.byteOffset + acc.byteOffset;
            const std::size_t compBytes = glb_detail::ComponentByteSize(acc.componentType);
            if (compBytes == 0u || (acc.componentType != 5121 && acc.componentType != 5123 && acc.componentType != 5125)) {
                return false;
            }
            if (acc.count > (std::size_t(-1) / compBytes) || !glb_detail::HasRange(binSize, base, acc.count * compBytes)) {
                return false;
            }
            raw.resize(acc.count);
            for (std::size_t i = 0; i < acc.count; ++i) {
                std::uint32_t idx = 0;
                if (acc.componentType == 5121) {
                    idx = binData[base + i];
                } else if (acc.componentType == 5123) {
                    std::uint16_t u16 = 0;
                    std::memcpy(&u16, binData + base + i * 2u, 2u);
                    idx = u16;
                } else {
                    std::memcpy(&idx, binData + base + i * 4u, 4u);
                }
                if (idx >= vCount) return false;
                raw[i] = idx;
            }
        } else {
            raw.resize(vCount);
            for (std::size_t i = 0; i < vCount; ++i) raw[i] = static_cast<std::uint32_t>(i);
        }

        outLocal.clear();
        if (mode == 4) { // TRIANGLES
            const std::size_t triCount = raw.size() / 3u;
            outLocal.assign(raw.begin(), raw.begin() + static_cast<std::ptrdiff_t>(triCount * 3u));
        } else if (mode == 5) { // TRIANGLE_STRIP
            for (std::size_t i = 0; i + 2 < raw.size(); ++i) {
                if ((i & 1u) == 0u) {
                    outLocal.push_back(raw[i]);
                    outLocal.push_back(raw[i + 1u]);
                    outLocal.push_back(raw[i + 2u]);
                } else {
                    outLocal.push_back(raw[i + 1u]);
                    outLocal.push_back(raw[i]);
                    outLocal.push_back(raw[i + 2u]);
                }
            }
        } else if (mode == 6) { // TRIANGLE_FAN
            for (std::size_t i = 1; i + 1 < raw.size(); ++i) {
                outLocal.push_back(raw[0]);
                outLocal.push_back(raw[i]);
                outLocal.push_back(raw[i + 1u]);
            }
        } else {
            return false;
        }
        return !outLocal.empty();
    };

    const auto* meshesArr = root.Find("meshes");
    if (!meshesArr || meshesArr->type != json::JsonValue::Type::Array || meshesArr->arrVal.empty()) return false;

    // Parse nodes and parent links.
    std::vector<GlbNode3D> nodes;
    if (const auto* nodesArr = root.Find("nodes"); nodesArr && nodesArr->type == json::JsonValue::Type::Array) {
        nodes.reserve(nodesArr->arrVal.size());
        for (const auto& obj : nodesArr->arrVal) {
            GlbNode3D node;
            node.name = obj.GetString("name", "");
            node.meshIndex = obj.GetInt("mesh", -1);
            node.skinIndex = obj.GetInt("skin", -1);
            float mat[16]{};
            if (glb_detail::ReadJsonFloatArray(obj.Find("matrix"), mat, 16u)) {
                node.hasMatrix = true;
                std::memcpy(node.matrix.m, mat, sizeof(mat));
            }
            float t[3]{};
            if (glb_detail::ReadJsonFloatArray(obj.Find("translation"), t, 3u)) {
                node.translation = {t[0], t[1], t[2]};
            }
            float r[4]{};
            if (glb_detail::ReadJsonFloatArray(obj.Find("rotation"), r, 4u)) {
                node.rotation = QuatNormalize({r[0], r[1], r[2], r[3]});
            }
            float s[3]{};
            if (glb_detail::ReadJsonFloatArray(obj.Find("scale"), s, 3u)) {
                node.scale = {s[0], s[1], s[2]};
            }
            if (const auto* chArr = obj.Find("children"); chArr && chArr->type == json::JsonValue::Type::Array) {
                for (const auto& ch : chArr->arrVal) {
                    if (ch.type == json::JsonValue::Type::Number) {
                        node.children.push_back(static_cast<int>(std::llround(ch.numVal)));
                    }
                }
            }
            nodes.push_back(std::move(node));
        }
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            for (int ch : nodes[i].children) {
                if (ch >= 0 && static_cast<std::size_t>(ch) < nodes.size() &&
                    static_cast<std::size_t>(ch) != i && nodes[static_cast<std::size_t>(ch)].parent < 0) {
                    nodes[static_cast<std::size_t>(ch)].parent = static_cast<int>(i);
                }
            }
        }
    }

    // Parse primary skin if any node references a valid skins[] entry.
    const auto* skinsArr = root.Find("skins");
    int targetSkinIdx = -1;
    int primaryMeshNodeIdx = -1;
    if (skinsArr && skinsArr->type == json::JsonValue::Type::Array) {
        for (std::size_t ni = 0; ni < nodes.size(); ++ni) {
            const int si = nodes[ni].skinIndex;
            if (si >= 0 && static_cast<std::size_t>(si) < skinsArr->arrVal.size() &&
                nodes[ni].meshIndex >= 0 && static_cast<std::size_t>(nodes[ni].meshIndex) < meshesArr->arrVal.size()) {
                const auto* jointsVal = skinsArr->arrVal[static_cast<std::size_t>(si)].Find("joints");
                if (jointsVal && jointsVal->type == json::JsonValue::Type::Array && !jointsVal->arrVal.empty()) {
                    targetSkinIdx = si;
                    primaryMeshNodeIdx = static_cast<int>(ni);
                    break;
                }
            }
        }
    }

    if (targetSkinIdx >= 0) {
        const auto& skinObj = skinsArr->arrVal[static_cast<std::size_t>(targetSkinIdx)];
        out->skeleton.nodes = nodes;
        out->skeleton.meshNodeIndex = primaryMeshNodeIdx;
        if (const auto* jointsArr = skinObj.Find("joints"); jointsArr && jointsArr->type == json::JsonValue::Type::Array) {
            for (const auto& jv : jointsArr->arrVal) {
                if (out->skeleton.jointNodes.size() >= kMaxSkinBones3D) break;
                if (jv.type == json::JsonValue::Type::Number) {
                    const int jNode = static_cast<int>(std::llround(jv.numVal));
                    out->skeleton.jointNodes.push_back(jNode);
                }
            }
        }
        const int ibmAcc = skinObj.GetInt("inverseBindMatrices", -1);
        if (ibmAcc >= 0) {
            (void)readMat4Array(ibmAcc, out->skeleton.inverseBindMatrices);
        }
        if (out->skeleton.inverseBindMatrices.size() < out->skeleton.jointNodes.size()) {
            out->skeleton.inverseBindMatrices.resize(out->skeleton.jointNodes.size(), Mat4Identity());
        } else if (out->skeleton.inverseBindMatrices.size() > out->skeleton.jointNodes.size()) {
            out->skeleton.inverseBindMatrices.resize(out->skeleton.jointNodes.size());
        }
    }

    // Collect (meshIndex, bakeNodeTransform) pairs to merge.
    struct MeshDrawItem { int meshIndex{-1}; bool bakeTransform{false}; Mat4RowMajor world{}; };
    std::vector<MeshDrawItem> drawItems;
    if (targetSkinIdx >= 0) {
        for (std::size_t ni = 0; ni < nodes.size(); ++ni) {
            if (nodes[ni].skinIndex == targetSkinIdx &&
                nodes[ni].meshIndex >= 0 && static_cast<std::size_t>(nodes[ni].meshIndex) < meshesArr->arrVal.size()) {
                drawItems.push_back({nodes[ni].meshIndex, false, Mat4Identity()});
            }
        }
    } else if (!nodes.empty()) {
        const std::vector<Mat4RowMajor> globals = glb_detail::ComputeNodeGlobals(nodes);
        for (std::size_t ni = 0; ni < nodes.size(); ++ni) {
            if (nodes[ni].meshIndex >= 0 && static_cast<std::size_t>(nodes[ni].meshIndex) < meshesArr->arrVal.size()) {
                drawItems.push_back({nodes[ni].meshIndex, true, globals[ni]});
            }
        }
    }
    if (drawItems.empty()) {
        for (std::size_t mi = 0; mi < meshesArr->arrVal.size(); ++mi) {
            drawItems.push_back({static_cast<int>(mi), false, Mat4Identity()});
        }
    }

    const std::size_t maxBone = out->skeleton.jointNodes.size();
    bool anySkinnedPrimitive = false;

    for (const auto& item : drawItems) {
        const auto& meshObj = meshesArr->arrVal[static_cast<std::size_t>(item.meshIndex)];
        const auto* primArr = meshObj.Find("primitives");
        if (!primArr || primArr->type != json::JsonValue::Type::Array) continue;

        for (const auto& primObj : primArr->arrVal) {
            const auto* attrs = primObj.Find("attributes");
            if (!attrs || attrs->type != json::JsonValue::Type::Object) continue;
            const int posAccIdx = attrs->GetInt("POSITION", -1);
            if (posAccIdx < 0) continue;

            std::vector<float> posFloats;
            if (!readFloatVec(posAccIdx, 3u, posFloats)) continue;
            const std::size_t vCount = posFloats.size() / 3u;
            if (vCount == 0u) continue;

            const int normAccIdx = attrs->GetInt("NORMAL", -1);
            std::vector<float> normFloats;
            const bool hasNormals = normAccIdx >= 0 && readFloatVec(normAccIdx, 3u, normFloats) && normFloats.size() == vCount * 3u;

            const int uvAccIdx = attrs->GetInt("TEXCOORD_0", -1);
            std::vector<float> uvFloats;
            const bool hasUvs = uvAccIdx >= 0 && readFloatVec(uvAccIdx, 2u, uvFloats) && uvFloats.size() == vCount * 2u;

            const int jointsAccIdx = attrs->GetInt("JOINTS_0", -1);
            const int weightsAccIdx = attrs->GetInt("WEIGHTS_0", -1);
            std::vector<std::array<std::uint32_t, 4>> jointsVec;
            std::vector<float> weightsFloats;
            const bool hasSkinAttrs =
                out->skeleton.Valid() &&
                jointsAccIdx >= 0 && weightsAccIdx >= 0 &&
                readJointsVec4(jointsAccIdx, jointsVec) && jointsVec.size() == vCount &&
                readFloatVec(weightsAccIdx, 4u, weightsFloats) && weightsFloats.size() == vCount * 4u;

            const int idxAccIdx = primObj.GetInt("indices", -1);
            const int mode = primObj.GetInt("mode", 4);
            std::vector<std::uint32_t> localIndices;
            if (!readPrimitiveIndices(idxAccIdx, vCount, mode, localIndices)) continue;

            const std::uint32_t baseVertex = static_cast<std::uint32_t>(out->vertices.size());
            out->vertices.resize(out->vertices.size() + vCount);
            for (std::size_t i = 0; i < vCount; ++i) {
                auto& dst = out->vertices[baseVertex + i];
                dst = MeshVertex3D{};
                Float3 p{posFloats[i * 3u + 0u], posFloats[i * 3u + 1u], posFloats[i * 3u + 2u]};
                if (item.bakeTransform) p = Mat4TransformPoint(item.world, p);
                dst.pos[0] = p.x;
                dst.pos[1] = p.y;
                dst.pos[2] = p.z;
                if (hasNormals) {
                    Float3 n{normFloats[i * 3u + 0u], normFloats[i * 3u + 1u], normFloats[i * 3u + 2u]};
                    if (item.bakeTransform) n = Float3Normalize(Mat4TransformVector(item.world, n));
                    dst.normal[0] = n.x;
                    dst.normal[1] = n.y;
                    dst.normal[2] = n.z;
                }
                if (hasUvs) {
                    dst.uv[0] = uvFloats[i * 2u + 0u];
                    dst.uv[1] = uvFloats[i * 2u + 1u];
                }
                if (hasSkinAttrs) {
                    float sumW = 0.0f;
                    float w[4]{};
                    for (std::size_t e = 0; e < 4u; ++e) {
                        const float rawW = weightsFloats[i * 4u + e];
                        w[e] = (std::isfinite(rawW) && rawW > 0.0f) ? rawW : 0.0f;
                        sumW += w[e];
                        dst.joints[e] = maxBone > 0u
                            ? std::min<std::uint32_t>(jointsVec[i][e], static_cast<std::uint32_t>(maxBone - 1u))
                            : 0u;
                    }
                    if (sumW > 1e-6f) {
                        for (std::size_t e = 0; e < 4u; ++e) dst.weights[e] = w[e] / sumW;
                    } else {
                        dst.joints[0] = 0u; dst.joints[1] = 0u; dst.joints[2] = 0u; dst.joints[3] = 0u;
                        dst.weights[0] = 1.0f; dst.weights[1] = 0.0f; dst.weights[2] = 0.0f; dst.weights[3] = 0.0f;
                    }
                }
            }

            const std::size_t idxBase = out->indices.size();
            out->indices.reserve(idxBase + localIndices.size());
            for (std::uint32_t idx : localIndices) out->indices.push_back(baseVertex + idx);
            if (!hasNormals) {
                glb_detail::ComputeFlatNormalsRange(out->vertices, out->indices, idxBase, localIndices.size());
            }
            if (hasSkinAttrs) anySkinnedPrimitive = true;
        }
    }

    if (!out->Valid()) return false;
    out->hasSkin = anySkinnedPrimitive && out->skeleton.Valid();

    // Parse glTF animations (TRS channels + LINEAR/STEP/CUBICSPLINE samplers).
    if (out->hasSkin) {
        if (const auto* animsArr = root.Find("animations"); animsArr && animsArr->type == json::JsonValue::Type::Array) {
            out->skeleton.animations.reserve(animsArr->arrVal.size());
            for (const auto& animObj : animsArr->arrVal) {
                GlbAnimationClip3D clip;
                clip.name = animObj.GetString("name", "");
                if (const auto* sampArr = animObj.Find("samplers"); sampArr && sampArr->type == json::JsonValue::Type::Array) {
                    clip.samplers.reserve(sampArr->arrVal.size());
                    for (const auto& sObj : sampArr->arrVal) {
                        GlbAnimSampler3D samp;
                        const std::string interp = sObj.GetString("interpolation", "LINEAR");
                        if (interp == "STEP") samp.interpolation = GlbAnimInterpolation::Step;
                        else if (interp == "CUBICSPLINE") samp.interpolation = GlbAnimInterpolation::CubicSpline;
                        else samp.interpolation = GlbAnimInterpolation::Linear;

                        const int inAcc = sObj.GetInt("input", -1);
                        const int outAcc = sObj.GetInt("output", -1);
                        if (inAcc >= 0 && outAcc >= 0 && static_cast<std::size_t>(outAcc) < accessors.size()) {
                            (void)readFloatVec(inAcc, 1u, samp.times);
                            const auto& outA = accessors[static_cast<std::size_t>(outAcc)];
                            if (outA.type == "VEC4") samp.components = 4u;
                            else if (outA.type == "VEC3") samp.components = 3u;
                            else if (outA.type == "VEC2") samp.components = 2u;
                            else samp.components = 1u;
                            (void)readFloatVec(outAcc, samp.components, samp.values);
                            if (!samp.times.empty() && std::isfinite(samp.times.back())) {
                                clip.duration = std::max(clip.duration, samp.times.back());
                            }
                        }
                        clip.samplers.push_back(std::move(samp));
                    }
                }
                if (const auto* chArr = animObj.Find("channels"); chArr && chArr->type == json::JsonValue::Type::Array) {
                    clip.channels.reserve(chArr->arrVal.size());
                    for (const auto& cObj : chArr->arrVal) {
                        const auto* target = cObj.Find("target");
                        if (!target || target->type != json::JsonValue::Type::Object) continue;
                        const int nodeIdx = target->GetInt("node", -1);
                        const int samplerIdx = cObj.GetInt("sampler", -1);
                        const std::string path = target->GetString("path", "");
                        GlbAnimTargetPath targetPath{};
                        if (path == "translation") targetPath = GlbAnimTargetPath::Translation;
                        else if (path == "rotation") targetPath = GlbAnimTargetPath::Rotation;
                        else if (path == "scale") targetPath = GlbAnimTargetPath::Scale;
                        else continue;
                        if (nodeIdx < 0 || static_cast<std::size_t>(nodeIdx) >= out->skeleton.nodes.size()) continue;
                        if (samplerIdx < 0 || static_cast<std::size_t>(samplerIdx) >= clip.samplers.size()) continue;
                        clip.channels.push_back({nodeIdx, targetPath, samplerIdx});
                    }
                }
                if (!clip.channels.empty()) {
                    out->skeleton.animations.push_back(std::move(clip));
                }
            }
        }
    }
    return true;
}

// Pure-logic fog factor in [0, 1]: 0 = no fog (full object color), 1 = full fog color.
inline double EvaluateFogFactor(FogMode mode, double startOrDensity, double end, double distance) noexcept {
    if (!std::isfinite(distance) || distance < 0.0) distance = 0.0;
    if (mode == FogMode::Linear) {
        const double denom = end - startOrDensity;
        if (!std::isfinite(denom) || denom <= 1e-6) return 0.0;
        return std::clamp((distance - startOrDensity) / denom, 0.0, 1.0);
    }
    const double d = std::max(0.0, startOrDensity);
    return std::clamp(1.0 - std::exp(-d * distance), 0.0, 1.0);
}

// 16-byte aligned light payload matching HLSL `cbuffer WhaleScene3D` (up to 12 lights).
struct alignas(16) GpuLight3D {
    float posAndType[4]{};      // xyz = position, w = 0:Point, 1:Spot, 2:Tube, 3:Directional
    float dirAndRange[4]{};     // xyz = normalized direction, w = range (0=unbounded)
    float colorAndIntensity[4]{}; // rgb = color, w = intensity
    float spotParams[4]{};      // x = innerCos, y = outerCos, z/w = reserved
};

struct alignas(16) GpuScene3DConstants {
    float viewProj[16]{};
    float cameraPosAndAmbient[4]{0.0f, 0.0f, -4.0f, 0.22f};
    float fogColorAndEnabled[4]{0.08f, 0.10f, 0.14f, 0.0f};
    float fogParams[4]{0.0f, 5.0f, 25.0f, 0.0f}; // x=mode(0=linear,1=exp), y=startOrDensity, z=end, w=lightCount
    GpuLight3D lights[kMaxLightsPerScene]{};
};

struct alignas(16) GpuMeshObject3DConstants {
    float world[16]{};
    float baseColor[4]{1.0f, 1.0f, 1.0f, 1.0f};
    float materialParams[4]{0.5f, 0.1f, 0.0f, 1.0f}; // x=roughness, y=metallic, z=hasTexture, w=opacity
};

struct alignas(16) GpuMeshSkin3DConstants {
    float bones[kMaxSkinBones3D][16]{};
    std::uint32_t skinParams[4]{0u, 0u, 0u, 0u}; // x=skinEnabled, y=boneCount
};
static_assert(sizeof(GpuMeshSkin3DConstants) == kMaxSkinBones3D * 64u + 16u);

inline bool SceneIsThreeD(const SceneDefinition& scene) noexcept {
    return scene.spatial == SceneSpatialMode::ThreeD;
}

} // namespace whaledesk::content
