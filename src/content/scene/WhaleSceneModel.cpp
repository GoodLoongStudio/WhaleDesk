#include "whaledesk/WhaleFontAssetPolicy.h"
#include "whaledesk/WhaleSceneModel.h"
#include "whaledesk/WhaleSpriteBlendMode.h"
#include "whaledesk/WhaleSpriteEffectPolicy.h"
#include "whaledesk/WhaleSpriteMaskPolicy.h"
#include "whaledesk/WhaleVideoAssetPolicy.h"

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <filesystem>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace fs = std::filesystem;

namespace whaledesk::content {
namespace {

bool Fail(std::wstring* error, std::wstring message) {
    if (error) *error = std::move(message);
    return false;
}

std::wstring Lower(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(ch));
    });
    return value;
}

bool HasPrefix(std::wstring_view value, std::wstring_view prefix) noexcept {
    return value.size() >= prefix.size() && value.substr(0, prefix.size()) == prefix;
}

// File-local rather than shared: these two lookups are only needed by validation, and
// putting them in a header would drag WhaleSceneRuntimeModel's PropertyAddress into this
// layer for no other reason.
const AssetDefinition* FindAsset(const SceneDefinition& scene, std::wstring_view id) noexcept {
    for (const auto& asset : scene.assets) {
        if (asset.id == id) return &asset;
    }
    return nullptr;
}

const PropertyDefinition* FindProperty(const SceneComponentDefinition& component,
                                       std::wstring_view name) noexcept {
    for (const auto& property : component.properties) {
        if (property.name == name) return &property;
    }
    return nullptr;
}

bool PropertyTypeMatches(const PropertyDefinition& property) noexcept {
    switch (property.type) {
    case PropertyType::Bool:
        return std::holds_alternative<bool>(property.defaultValue);
    case PropertyType::Int:
        return std::holds_alternative<std::int64_t>(property.defaultValue);
    case PropertyType::Float:
        return std::holds_alternative<double>(property.defaultValue);
    case PropertyType::String:
        return std::holds_alternative<std::wstring>(property.defaultValue);
    case PropertyType::Vec2:
        return std::holds_alternative<Vec2>(property.defaultValue);
    case PropertyType::Vec3:
        return std::holds_alternative<Vec3>(property.defaultValue);
    case PropertyType::Vec4:
        return std::holds_alternative<Vec4>(property.defaultValue);
    case PropertyType::Color:
        return std::holds_alternative<Color4>(property.defaultValue);
    case PropertyType::AssetReference:
        return std::holds_alternative<AssetReference>(property.defaultValue);
    }
    return false;
}

} // namespace

const SceneNodeDefinition* WhaleSceneModel::FindNode(const SceneDefinition& scene, std::wstring_view id) noexcept {
    for (const auto& node : scene.nodes) {
        if (node.id == id) return &node;
    }
    return nullptr;
}

const SceneComponentDefinition* WhaleSceneModel::FindComponent(
    const SceneDefinition& scene, std::wstring_view id) noexcept {
    for (const auto& node : scene.nodes) {
        for (const auto& component : node.components) {
            if (component.id == id) return &component;
        }
    }
    return nullptr;
}

bool WhaleSceneModel::Validate(const SceneDefinition& scene, std::wstring* error) {
    if (scene.schemaVersion != kSchemaVersion)
        return Fail(error, L"Unsupported Whale Scene schema version.");
    if (!HasPrefix(scene.id, L"scene://"))
        return Fail(error, L"Scene id must use the scene:// stable-id scheme.");
    if (!HasPrefix(scene.rootNodeId, L"node://"))
        return Fail(error, L"Scene rootNodeId must use the node:// stable-id scheme.");
    if (scene.nodes.empty())
        return Fail(error, L"Scene must contain at least one node.");

    std::unordered_map<std::wstring, const SceneNodeDefinition*> nodes;
    std::unordered_set<std::wstring> componentIds;
    for (const auto& node : scene.nodes) {
        if (!HasPrefix(node.id, L"node://"))
            return Fail(error, L"Every node id must use the node:// stable-id scheme.");
        if (!nodes.emplace(node.id, &node).second)
            return Fail(error, L"Duplicate scene node id: " + node.id);

        for (const auto& component : node.components) {
            if (!HasPrefix(component.id, L"component://"))
                return Fail(error, L"Every component id must use the component:// stable-id scheme.");
            if (!componentIds.emplace(component.id).second)
                return Fail(error, L"Duplicate component id: " + component.id);

            std::unordered_set<std::wstring> propertyNames;
            for (const auto& property : component.properties) {
                if (property.name.empty())
                    return Fail(error, L"Component property names cannot be empty.");
                if (!propertyNames.emplace(property.name).second)
                    return Fail(error, L"Duplicate component property: " + property.name);
                if (!PropertyTypeMatches(property))
                    return Fail(error, L"Component property default value does not match its declared type: " + property.name);
                // WALL-01 锚点的静态类型门:transform 组件若声明 anchor,必须是
                // vec2。值域不在这里拒 —— 越界/非有限值由渲染侧的 NormalizeAnchor
                // 逐分量回退默认,与自由属性"声明了未消费、值不合法就宽容"的既有
                // 风格一致;这里只锁类型,写错类型(比如 float)才会在加载期被点名。
                if (component.kind == ComponentKind::Transform &&
                    property.name == L"anchor" &&
                    property.type != PropertyType::Vec2)
                    return Fail(error, L"Transform anchor property must be a vec2: " + component.id);
            }

            // A SpriteRenderer names its image through a `texture` asset reference. This
            // is the one place the rule lives: without it, a typo'd or missing asset id
            // would pass validation and then surface as a blank rectangle at render
            // time, which reads as a renderer bug rather than an authoring mistake.
            // (The property itself needs no special-casing — assetReference is already a
            // general property type, and WhaleAssetDatabase already tracks the dependency.)
            if (component.kind == ComponentKind::SpriteRenderer) {
                const auto* texture = FindProperty(component, L"texture");
                if (texture) {
                    const auto* reference = std::get_if<AssetReference>(&texture->defaultValue);
                    if (!reference)
                        return Fail(error, L"SpriteRenderer texture must be an assetReference: " + component.id);
                    if (!reference->id.empty()) {
                        const auto* asset = FindAsset(scene, reference->id);
                        if (!asset)
                            return Fail(error, L"SpriteRenderer texture references a missing asset: " + reference->id);
                        if (asset->type != AssetType::Image)
                            return Fail(error, L"SpriteRenderer texture must reference an Image asset: " + reference->id);
                    }
                }
                const auto* blendMode = FindProperty(component, L"blendMode");
                if (blendMode) {
                    const auto* text = std::get_if<std::wstring>(&blendMode->defaultValue);
                    if (blendMode->type != PropertyType::String || !text)
                        return Fail(error, L"SpriteRenderer blendMode must be a string: " + component.id);
                    SpriteBlendMode parsed = SpriteBlendMode::Normal;
                    if (!ParseSpriteBlendMode(*text, &parsed))
                        return Fail(error,
                            L"SpriteRenderer blendMode must be normal, additive, multiply, or screen: " +
                            *text + L" (component " + component.id + L")");
                }
                const auto* maskTexture = FindProperty(component, L"maskTexture");
                if (maskTexture) {
                    const auto* reference = std::get_if<AssetReference>(&maskTexture->defaultValue);
                    if (maskTexture->type != PropertyType::AssetReference || !reference)
                        return Fail(error, L"SpriteRenderer maskTexture must be an assetReference: " + component.id);
                    if (!reference->id.empty()) {
                        const auto* asset = FindAsset(scene, reference->id);
                        if (!asset)
                            return Fail(error, L"SpriteRenderer maskTexture references a missing asset: " + reference->id);
                        if (asset->type != AssetType::Image)
                            return Fail(error, L"SpriteRenderer maskTexture must reference an Image asset: " + reference->id);
                    }
                }
                const auto* maskChannel = FindProperty(component, L"maskChannel");
                if (maskChannel) {
                    const auto* text = std::get_if<std::wstring>(&maskChannel->defaultValue);
                    if (maskChannel->type != PropertyType::String || !text)
                        return Fail(error, L"SpriteRenderer maskChannel must be a string: " + component.id);
                    SpriteMaskChannel parsed = SpriteMaskChannel::Luma;
                    if (!ParseSpriteMaskChannel(*text, &parsed))
                        return Fail(error,
                            L"SpriteRenderer maskChannel must be luma, alpha, red, or invertLuma: " +
                            *text + L" (component " + component.id + L")");
                }
                const auto* effect = FindProperty(component, L"effect");
                SpriteEffectKind parsedEffect = SpriteEffectKind::None;
                if (effect) {
                    const auto* text = std::get_if<std::wstring>(&effect->defaultValue);
                    if (effect->type != PropertyType::String || !text)
                        return Fail(error, L"SpriteRenderer effect must be a string: " + component.id);
                    if (!ParseSpriteEffectKind(*text, &parsedEffect))
                        return Fail(error,
                            L"SpriteRenderer effect must be none, depthParallax, waterFlow, ripple, or foliageSway: " +
                            *text + L" (component " + component.id + L")");
                    if (parsedEffect != SpriteEffectKind::None) {
                        const auto* texRef = texture ? std::get_if<AssetReference>(&texture->defaultValue) : nullptr;
                        if (!texRef || texRef->id.empty()) {
                            return Fail(error,
                                L"SpriteRenderer effect \"" + *text +
                                L"\" requires a non-empty texture assetReference: " + component.id);
                        }
                        if (parsedEffect == SpriteEffectKind::DepthParallax) {
                            const auto* maskRef = maskTexture ? std::get_if<AssetReference>(&maskTexture->defaultValue) : nullptr;
                            if (!maskRef || maskRef->id.empty()) {
                                return Fail(error,
                                    L"SpriteRenderer effect \"depthParallax\" requires a non-empty maskTexture depth map: " +
                                    component.id);
                            }
                        }
                    }
                }
                auto validateFloatProp = [&](std::wstring_view propName, double lo, double hi) -> bool {
                    const auto* prop = FindProperty(component, propName);
                    if (!prop) return true;
                    const auto* val = std::get_if<double>(&prop->defaultValue);
                    if (prop->type != PropertyType::Float || !val || !std::isfinite(*val) || *val < lo || *val > hi) {
                        return Fail(error,
                            L"SpriteRenderer " + std::wstring(propName) + L" is invalid or out of range: " + component.id);
                    }
                    return true;
                };
                if (!validateFloatProp(L"effectStrength", 0.0, 0.25) ||
                    !validateFloatProp(L"effectSpeed", -20.0, 20.0) ||
                    !validateFloatProp(L"effectFrequency", 0.1, 100.0) ||
                    !validateFloatProp(L"effectFocus", 0.0, 1.0))
                    return false;
                auto validateVec2Prop = [&](std::wstring_view propName) -> bool {
                    const auto* prop = FindProperty(component, propName);
                    if (!prop) return true;
                    const auto* val = std::get_if<Vec2>(&prop->defaultValue);
                    if (prop->type != PropertyType::Vec2 || !val || !std::isfinite(val->x) || !std::isfinite(val->y)) {
                        return Fail(error,
                            L"SpriteRenderer " + std::wstring(propName) + L" must be a finite vec2: " + component.id);
                    }
                    return true;
                };
                if (!validateVec2Prop(L"effectDirection") || !validateVec2Prop(L"effectCenter"))
                    return false;
            }
            if (component.kind == ComponentKind::TextRenderer) {
                const auto* fontAsset = FindProperty(component, L"fontAsset");
                if (fontAsset) {
                    const auto* reference = std::get_if<AssetReference>(&fontAsset->defaultValue);
                    if (fontAsset->type != PropertyType::AssetReference || !reference)
                        return Fail(error, L"TextRenderer fontAsset must be an assetReference: " + component.id);
                    if (!reference->id.empty()) {
                        const auto* asset = FindAsset(scene, reference->id);
                        if (!asset)
                            return Fail(error, L"TextRenderer fontAsset references a missing asset: " + reference->id);
                        if (asset->type != AssetType::Font)
                            return Fail(error, L"TextRenderer fontAsset must reference a Font asset: " + reference->id);
                    }
                }
            }
            if (component.kind == ComponentKind::VideoRenderer) {
                const auto* videoProp = FindProperty(component, L"video");
                if (!videoProp) videoProp = FindProperty(component, L"source");
                if (videoProp) {
                    const auto* reference = std::get_if<AssetReference>(&videoProp->defaultValue);
                    if (videoProp->type != PropertyType::AssetReference || !reference)
                        return Fail(error, L"VideoRenderer video must be an assetReference: " + component.id);
                    if (!reference->id.empty()) {
                        const auto* asset = FindAsset(scene, reference->id);
                        if (!asset)
                            return Fail(error, L"VideoRenderer video references a missing asset: " + reference->id);
                        if (asset->type != AssetType::Video)
                            return Fail(error, L"VideoRenderer video must reference a Video asset: " + reference->id);
                    }
                }
                const auto* rate = FindProperty(component, L"playbackRate");
                if (rate) {
                    const auto* val = std::get_if<double>(&rate->defaultValue);
                    if (rate->type != PropertyType::Float || !val || !std::isfinite(*val) || *val < 0.1 || *val > 4.0)
                        return Fail(error, L"VideoRenderer playbackRate must be in [0.1, 4.0]: " + component.id);
                }
                const auto* blendMode = FindProperty(component, L"blendMode");
                if (blendMode) {
                    const auto* text = std::get_if<std::wstring>(&blendMode->defaultValue);
                    SpriteBlendMode parsed = SpriteBlendMode::Normal;
                    if (blendMode->type != PropertyType::String || !text || !ParseSpriteBlendMode(*text, &parsed))
                        return Fail(error, L"VideoRenderer blendMode is invalid: " + component.id);
                }
                const auto* maskTexture = FindProperty(component, L"maskTexture");
                if (maskTexture) {
                    const auto* reference = std::get_if<AssetReference>(&maskTexture->defaultValue);
                    if (maskTexture->type != PropertyType::AssetReference || !reference)
                        return Fail(error, L"VideoRenderer maskTexture must be an assetReference: " + component.id);
                    if (!reference->id.empty()) {
                        const auto* asset = FindAsset(scene, reference->id);
                        if (!asset || asset->type != AssetType::Image)
                            return Fail(error, L"VideoRenderer maskTexture must reference an Image asset: " + reference->id);
                    }
                }
            }
        }
    }

    const auto root = nodes.find(scene.rootNodeId);
    if (root == nodes.end())
        return Fail(error, L"rootNodeId does not resolve to a scene node.");
    if (!root->second->parentId.empty())
        return Fail(error, L"Root scene node must not have a parent.");

    for (const auto& [id, node] : nodes) {
        if (id == scene.rootNodeId) continue;
        if (node->parentId.empty())
            return Fail(error, L"Every non-root node must have a parent: " + id);
        if (node->parentId == id)
            return Fail(error, L"Scene node cannot parent itself: " + id);
        if (!nodes.contains(node->parentId))
            return Fail(error, L"Scene node parent does not exist: " + node->parentId);

        std::unordered_set<std::wstring> ancestry;
        const SceneNodeDefinition* current = node;
        while (!current->parentId.empty()) {
            if (!ancestry.emplace(current->id).second)
                return Fail(error, L"Cycle detected in scene node hierarchy at: " + current->id);
            const auto parent = nodes.find(current->parentId);
            if (parent == nodes.end())
                return Fail(error, L"Scene node parent does not exist: " + current->parentId);
            current = parent->second;
        }
        if (current->id != scene.rootNodeId)
            return Fail(error, L"Scene node hierarchy is not connected to root: " + id);
    }

    std::unordered_map<std::wstring, AssetType> assets;
    for (const auto& asset : scene.assets) {
        if (!HasPrefix(asset.id, L"asset://"))
            return Fail(error, L"Every asset id must use the asset:// stable-id scheme.");
        if (asset.source.empty())
            return Fail(error, L"Asset source cannot be empty: " + asset.id);
        if (!assets.emplace(asset.id, asset.type).second)
            return Fail(error, L"Duplicate asset id: " + asset.id);
    }

    // The mesh extension set is deliberately narrow: only the formats a v1 loader
    // is planned to accept. Declaring an unsupported extension is caught here rather
    // than surfacing later as a loader failure with no authoring context.
    for (const auto& asset : scene.assets) {
        if (asset.type == AssetType::Mesh) {
            const auto extension = Lower(fs::path(asset.source).extension().wstring());
            if (extension != L".obj" && extension != L".fbx" &&
                extension != L".gltf" && extension != L".glb") {
                return Fail(error, L"Mesh asset must use a .obj, .fbx, .gltf, or .glb source: " + asset.id);
            }
        } else if (asset.type == AssetType::Font) {
            if (!IsSupportedFontExtension(asset.source)) {
                return Fail(error, L"Font asset must use a .ttf, .otf, .ttc, or .otc source: " + asset.id);
            }
        } else if (asset.type == AssetType::Video) {
            if (!IsSupportedVideoExtension(asset.source)) {
                return Fail(error, L"Video asset must use a .mp4, .m4v, .mov, .wmv, .webm, .mkv, or .avi source: " + asset.id);
            }
        }
    }

    std::unordered_set<std::wstring> shaderIds;
    for (const auto& shader : scene.shaders) {
        if (!HasPrefix(shader.id, L"shader://"))
            return Fail(error, L"Every shader id must use the shader:// stable-id scheme.");
        if (!shaderIds.emplace(shader.id).second)
            return Fail(error, L"Duplicate shader id: " + shader.id);
        if (shader.entryPoint.empty())
            return Fail(error, L"Shader entry point cannot be empty: " + shader.id);
        const auto asset = assets.find(shader.assetId);
        if (asset == assets.end() || asset->second != AssetType::Shader)
            return Fail(error, L"Shader must reference a Shader asset: " + shader.id);
    }

    if (error) error->clear();
    return true;
}

bool WhaleSceneModel::SelfTest() {
    SceneDefinition scene;
    scene.id = L"scene://self-test";
    scene.kind = ContentKind::Wallpaper;
    scene.rootNodeId = L"node://root";

    SceneNodeDefinition root;
    root.id = L"node://root";
    root.name = L"Root";
    root.components.push_back(SceneComponentDefinition{
        L"component://root/transform",
        ComponentKind::Transform,
        {
            PropertyDefinition{L"position", PropertyType::Vec2, Vec2{0.0, 0.0}},
            PropertyDefinition{L"opacity", PropertyType::Float, 1.0},
        },
    });

    SceneNodeDefinition background;
    background.id = L"node://background";
    background.name = L"Background";
    background.parentId = root.id;
    background.components.push_back(SceneComponentDefinition{
        L"component://background/material",
        ComponentKind::Material,
        {
            PropertyDefinition{L"intensity", PropertyType::Float, 0.8},
            PropertyDefinition{L"tint", PropertyType::Color, Color4{0.3, 0.7, 1.0, 1.0}},
        },
    });

    scene.nodes = {root, background};
    scene.assets.push_back(AssetDefinition{
        L"asset://shader/aurora",
        AssetType::Shader,
        L"shaders/aurora.hlsl",
    });
    scene.shaders.push_back(ShaderDefinition{
        L"shader://aurora",
        ShaderStage::Pixel,
        L"asset://shader/aurora",
        "main",
        true,
    });

    std::wstring error;
    if (!Validate(scene, &error)) return false;
    if (!FindNode(scene, L"node://background")) return false;
    if (!FindComponent(scene, L"component://background/material")) return false;

    SceneDefinition invalid = scene;
    invalid.nodes.push_back(background);
    if (Validate(invalid, &error)) return false;

    return true;
}

} // namespace whaledesk::content
