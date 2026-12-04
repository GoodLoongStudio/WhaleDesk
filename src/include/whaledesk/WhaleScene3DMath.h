#pragma once

// WE-D1: Pure-logic 3D math, Wavefront OBJ & glTF 2.0 (.glb) mesh parsing,
// built-in 3D primitives, 12-light packing, and Linear/Exponential fog evaluation.
// Zero Windows headers so it is verified in both Linux and MSVC pure-logic tests.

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

struct MeshVertex3D {
    float pos[3]{};
    float normal[3]{0.0f, 1.0f, 0.0f};
    float uv[2]{};
};

struct LoadedMesh3D {
    std::vector<MeshVertex3D> vertices;
    std::vector<std::uint32_t> indices;

    bool Valid() const noexcept { return !vertices.empty() && indices.size() >= 3 && (indices.size() % 3) == 0; }
};

inline bool IsSupportedMeshExtension(std::wstring_view path) noexcept {
    const auto dot = path.find_last_of(L'.');
    if (dot == std::wstring_view::npos) return false;
    std::wstring ext(path.substr(dot));
    for (wchar_t& ch : ext) ch = static_cast<wchar_t>(std::towlower(ch));
    return ext == L".obj" || ext == L".fbx" || ext == L".gltf" || ext == L".glb";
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
    mesh.vertices = {
        {{-h, 0.0f, -h}, {0.0f, 1.0f, 0.0f}, {0.0f, 1.0f}},
        {{-h, 0.0f,  h}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f}},
        {{ h, 0.0f,  h}, {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f}},
        {{ h, 0.0f, -h}, {0.0f, 1.0f, 0.0f}, {1.0f, 1.0f}},
    };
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

// Self-contained glTF 2.0 binary (.glb) parser for static triangle meshes.
inline bool ParseGlbMesh(const std::uint8_t* bytes, std::size_t size, LoadedMesh3D* out) {
    if (!bytes || size < 20 || !out) return false;
    out->vertices.clear();
    out->indices.clear();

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
    while (cursor + 8 <= totalLen) {
        const std::uint32_t chunkLen = readU32(cursor);
        const std::uint32_t chunkType = readU32(cursor + 4);
        cursor += 8;
        if (cursor + chunkLen > totalLen) return false;
        if (chunkType == 0x4E4F534Au) { // JSON
            jsonChunk = std::string_view(reinterpret_cast<const char*>(bytes + cursor), chunkLen);
        } else if (chunkType == 0x004E4942u) { // BIN
            binData = bytes + cursor;
            binSize = chunkLen;
        }
        cursor += chunkLen;
    }
    if (jsonChunk.empty() || !binData || binSize == 0) return false;

    // Minimal targeted extractor for glTF 2.0 bufferViews & accessors & first primitive.
    auto findIntField = [](std::string_view scope, std::string_view key, int fallback = -1) -> int {
        const std::string needle = "\"" + std::string(key) + "\"";
        const auto pos = scope.find(needle);
        if (pos == std::string_view::npos) return fallback;
        auto colon = scope.find(':', pos + needle.size());
        if (colon == std::string_view::npos) return fallback;
        ++colon;
        while (colon < scope.size() && (scope[colon] == ' ' || scope[colon] == '\t')) ++colon;
        if (colon >= scope.size()) return fallback;
        return std::atoi(std::string(scope.substr(colon, 16)).c_str());
    };

    auto splitArrayObjects = [](std::string_view text, std::string_view arrayKey) -> std::vector<std::string_view> {
        std::vector<std::string_view> objs;
        const std::string needle = "\"" + std::string(arrayKey) + "\"";
        const auto pos = text.find(needle);
        if (pos == std::string_view::npos) return objs;
        const auto lb = text.find('[', pos + needle.size());
        if (lb == std::string_view::npos) return objs;
        int depth = 0;
        std::size_t objStart = std::string_view::npos;
        for (std::size_t i = lb + 1; i < text.size(); ++i) {
            const char ch = text[i];
            if (ch == ']' && depth == 0) break;
            if (ch == '{') {
                if (depth == 0) objStart = i;
                ++depth;
            } else if (ch == '}') {
                --depth;
                if (depth == 0 && objStart != std::string_view::npos) {
                    objs.push_back(text.substr(objStart, i - objStart + 1));
                    objStart = std::string_view::npos;
                }
            }
        }
        return objs;
    };

    struct BufView { int byteOffset{0}; int byteLength{0}; int byteStride{0}; };
    struct Accessor { int bufferView{-1}; int byteOffset{0}; int componentType{0}; int count{0}; };

    std::vector<BufView> views;
    for (auto obj : splitArrayObjects(jsonChunk, "bufferViews")) {
        BufView bv;
        bv.byteOffset = std::max(0, findIntField(obj, "byteOffset", 0));
        bv.byteLength = std::max(0, findIntField(obj, "byteLength", 0));
        bv.byteStride = std::max(0, findIntField(obj, "byteStride", 0));
        views.push_back(bv);
    }
    std::vector<Accessor> accessors;
    for (auto obj : splitArrayObjects(jsonChunk, "accessors")) {
        Accessor acc;
        acc.bufferView = findIntField(obj, "bufferView", -1);
        acc.byteOffset = std::max(0, findIntField(obj, "byteOffset", 0));
        acc.componentType = findIntField(obj, "componentType", 0);
        acc.count = std::max(0, findIntField(obj, "count", 0));
        accessors.push_back(acc);
    }

    const int posAccIdx = findIntField(jsonChunk, "POSITION", -1);
    const int normAccIdx = findIntField(jsonChunk, "NORMAL", -1);
    const int uvAccIdx = findIntField(jsonChunk, "TEXCOORD_0", -1);
    const int idxAccIdx = findIntField(jsonChunk, "indices", -1);
    if (posAccIdx < 0 || static_cast<std::size_t>(posAccIdx) >= accessors.size()) return false;

    auto readAccessorVec = [&](int accIdx, int elems, std::vector<float>& dst) -> bool {
        if (accIdx < 0 || static_cast<std::size_t>(accIdx) >= accessors.size()) return false;
        const auto& acc = accessors[static_cast<std::size_t>(accIdx)];
        if (acc.componentType != 5126 || acc.count <= 0) return false; // FLOAT
        if (acc.bufferView < 0 || static_cast<std::size_t>(acc.bufferView) >= views.size()) return false;
        const auto& bv = views[static_cast<std::size_t>(acc.bufferView)];
        const std::size_t stride = bv.byteStride > 0 ? static_cast<std::size_t>(bv.byteStride)
                                                     : static_cast<std::size_t>(elems) * sizeof(float);
        const std::size_t base = static_cast<std::size_t>(bv.byteOffset + acc.byteOffset);
        if (base + static_cast<std::size_t>(acc.count - 1) * stride + static_cast<std::size_t>(elems) * sizeof(float) > binSize)
            return false;
        dst.resize(static_cast<std::size_t>(acc.count) * static_cast<std::size_t>(elems));
        for (int i = 0; i < acc.count; ++i) {
            std::memcpy(dst.data() + static_cast<std::size_t>(i) * static_cast<std::size_t>(elems),
                        binData + base + static_cast<std::size_t>(i) * stride,
                        static_cast<std::size_t>(elems) * sizeof(float));
        }
        return true;
    };

    std::vector<float> posFloats;
    if (!readAccessorVec(posAccIdx, 3, posFloats)) return false;
    const std::size_t vCount = posFloats.size() / 3;
    std::vector<float> normFloats;
    const bool hasNormals = readAccessorVec(normAccIdx, 3, normFloats) && normFloats.size() == vCount * 3;
    std::vector<float> uvFloats;
    const bool hasUvs = readAccessorVec(uvAccIdx, 2, uvFloats) && uvFloats.size() == vCount * 2;

    out->vertices.resize(vCount);
    for (std::size_t i = 0; i < vCount; ++i) {
        out->vertices[i].pos[0] = posFloats[i * 3 + 0];
        out->vertices[i].pos[1] = posFloats[i * 3 + 1];
        out->vertices[i].pos[2] = posFloats[i * 3 + 2];
        if (hasNormals) {
            out->vertices[i].normal[0] = normFloats[i * 3 + 0];
            out->vertices[i].normal[1] = normFloats[i * 3 + 1];
            out->vertices[i].normal[2] = normFloats[i * 3 + 2];
        }
        if (hasUvs) {
            out->vertices[i].uv[0] = uvFloats[i * 2 + 0];
            out->vertices[i].uv[1] = uvFloats[i * 2 + 1];
        }
    }

    if (idxAccIdx >= 0 && static_cast<std::size_t>(idxAccIdx) < accessors.size()) {
        const auto& acc = accessors[static_cast<std::size_t>(idxAccIdx)];
        if (acc.bufferView < 0 || static_cast<std::size_t>(acc.bufferView) >= views.size()) return false;
        const auto& bv = views[static_cast<std::size_t>(acc.bufferView)];
        const std::size_t base = static_cast<std::size_t>(bv.byteOffset + acc.byteOffset);
        if (acc.componentType == 5123) { // UNSIGNED_SHORT
            if (base + static_cast<std::size_t>(acc.count) * 2u > binSize) return false;
            out->indices.resize(static_cast<std::size_t>(acc.count));
            for (int i = 0; i < acc.count; ++i) {
                std::uint16_t idx = 0;
                std::memcpy(&idx, binData + base + static_cast<std::size_t>(i) * 2u, 2u);
                if (idx >= vCount) return false;
                out->indices[static_cast<std::size_t>(i)] = idx;
            }
        } else if (acc.componentType == 5125) { // UNSIGNED_INT
            if (base + static_cast<std::size_t>(acc.count) * 4u > binSize) return false;
            out->indices.resize(static_cast<std::size_t>(acc.count));
            for (int i = 0; i < acc.count; ++i) {
                std::uint32_t idx = 0;
                std::memcpy(&idx, binData + base + static_cast<std::size_t>(i) * 4u, 4u);
                if (idx >= vCount) return false;
                out->indices[static_cast<std::size_t>(i)] = idx;
            }
        } else {
            return false;
        }
    } else {
        out->indices.resize(vCount);
        for (std::size_t i = 0; i < vCount; ++i) out->indices[i] = static_cast<std::uint32_t>(i);
    }

    if (!out->Valid()) return false;
    if (!hasNormals) ComputeFlatNormalsIfMissing(*out);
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

inline bool SceneIsThreeD(const SceneDefinition& scene) noexcept {
    return scene.spatial == SceneSpatialMode::ThreeD;
}

} // namespace whaledesk::content
