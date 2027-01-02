import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const read = (rel) => fs.readFileSync(path.join(root, rel), 'utf8').replace(/\r\n/g, '\n');

const mathHeader = read('src/include/whaledesk/WhaleScene3DMath.h');
assert.ok(!/<windows\.h>/i.test(mathHeader), 'WhaleScene3DMath.h must stay Windows-header-free for Linux pure-logic tests');
assert.ok(!/WhaleUtf8\.h/.test(mathHeader), 'WhaleScene3DMath.h must not pull Win32 WhaleUtf8.h');
assert.ok(mathHeader.includes('#include "whaledesk/WhaleJson.h"'), 'ParseGlbMesh must use RFC-8259 WhaleJson.h');
assert.ok(mathHeader.includes('kMaxSkinBones3D = 256u'), 'kMaxSkinBones3D must be 256');
assert.ok(mathHeader.includes('static_assert(sizeof(MeshVertex3D) == 64u)'), 'MeshVertex3D must stay packed at 64 bytes');
assert.ok(mathHeader.includes('std::uint32_t joints[4]') && mathHeader.includes('float weights[4]'), 'MeshVertex3D must carry joints[4] and weights[4]');
assert.ok(mathHeader.includes('ext == L".vrm"'), 'IsSupportedMeshExtension must accept .vrm');
assert.ok(mathHeader.includes('EvaluateGlbSkinMatrices'), 'WhaleScene3DMath.h must export EvaluateGlbSkinMatrices');
assert.ok(mathHeader.includes('FindGlbAnimationClipIndex'), 'WhaleScene3DMath.h must export FindGlbAnimationClipIndex');
assert.ok(mathHeader.includes('QuatSlerp'), 'WhaleScene3DMath.h must implement quaternion SLERP');
assert.ok(mathHeader.includes('inverseBindMatrices'), 'ParseGlbMesh must parse inverseBindMatrices');
assert.ok(mathHeader.includes('JOINTS_0') && mathHeader.includes('WEIGHTS_0'), 'ParseGlbMesh must parse JOINTS_0 and WEIGHTS_0');
assert.ok(mathHeader.includes('GpuMeshSkin3DConstants'), 'WhaleScene3DMath.h must define GpuMeshSkin3DConstants');

const renderer = read('src/content/render/d3d11/WhaleSceneD3D11Renderer.cpp');
assert.ok(renderer.includes('cbuffer WhaleMeshSkin3D : register(b2)'), 'D3D11 VS must bind WhaleMeshSkin3D at register(b2)');
assert.ok(renderer.includes('row_major float4x4 WhaleSkinBones[256]'), 'D3D11 VS must declare 256-bone palette');
assert.ok(renderer.includes('BLENDINDICES0') && renderer.includes('BLENDWEIGHT0'), 'Mesh3DVertexInput must declare BLENDINDICES0 and BLENDWEIGHT0');
assert.ok(renderer.includes('DXGI_FORMAT_R32G32B32A32_UINT') && renderer.includes('DXGI_FORMAT_R32G32B32A32_FLOAT'), 'scene3DInputLayout must bind joints uint4 and weights float4');
assert.ok(renderer.includes('ext == L".glb" || ext == L".vrm"'), 'ResolveSceneMeshes3D must route .glb and .vrm through ParseGlbMesh');
assert.ok(renderer.includes('meshSkin3DBuffer'), 'Renderer must create, bind, upload, and reset meshSkin3DBuffer');
assert.ok(renderer.includes('EvaluateGlbSkinMatrices('), 'ExecuteScene3DMeshPass must evaluate bone matrices per frame');
assert.ok(renderer.includes('VSSetConstantBuffers(0, 3, vsCbs)'), 'ExecuteScene3DMeshPass must bind b0/b1/b2 to vertex shader');

const unitTest = read('src/tests/ScenePrimitivePolicyTest.cpp');
assert.ok(unitTest.includes('EvaluateGlbSkinMatrices') && unitTest.includes('Swing'), 'ScenePrimitivePolicyTest must verify animated rigged GLB skinning');
assert.ok(unitTest.includes('UNSIGNED_SHORT'), 'ScenePrimitivePolicyTest must test UNSIGNED_SHORT JOINTS_0 and normalized UBYTE WEIGHTS_0');

const d3dTest = read('src/tests/SceneD3D11TexturedSprite.cpp');
assert.ok(d3dTest.includes('Phase 13') && d3dTest.includes('rigged.glb'), 'SceneD3D11TexturedSprite must include Phase 13 GPU skinning pixel-readback test');

console.log('PASS native-gpu-skinning contract checks');
