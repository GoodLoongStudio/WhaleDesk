#pragma once

// WALL-01 / WE-A1: Shared, platform-independent sprite collection and node
// visibility inheritance for both the D2D and D3D11 scene backends.
//
// Why this is header-only and free of Windows headers:
//   * Both backends must agree on *which* SpriteRenderers draw and in *what*
//     order (painter's order = scene.nodes declaration order, component
//     declaration order within each node).
//   * A disabled ancestor hides its entire subtree; checking only `node.enabled`
//     lets children of a disabled group leak through.
//   * Keeping the traversal pure lets ScenePrimitivePolicyTest exercise every
//     edge case (multi-sprite order, disabled parent/grandparent, multi-sprite
//     node, cyclic parent guard) without a GPU or linking WhaleSceneModel.cpp.

#include "whaledesk/WhaleSceneModel.h"

#include <cstddef>
#include <string_view>
#include <vector>

namespace whaledesk::content {

struct SpriteDrawItem {
    const SceneNodeDefinition* node{};
    const SceneComponentDefinition* component{};
};

inline const SceneNodeDefinition* FindSceneNodeInline(
    const SceneDefinition& scene,
    std::wstring_view id) noexcept {
    if (id.empty()) return nullptr;
    for (const auto& candidate : scene.nodes) {
        if (candidate.id == id) return &candidate;
    }
    return nullptr;
}

// Returns true iff `node` and every reachable ancestor along `parentId` have
// `enabled == true`. Bounded by `scene.nodes.size() + 1` steps so a malformed
// cyclic parentId chain terminates cleanly instead of looping forever.
inline bool IsNodeEffectivelyEnabled(
    const SceneDefinition& scene,
    const SceneNodeDefinition& node) noexcept {
    const SceneNodeDefinition* current = &node;
    const std::size_t maxSteps = scene.nodes.size() + 1u;
    for (std::size_t depth = 0; current != nullptr && depth < maxSteps; ++depth) {
        if (!current->enabled) return false;
        if (current->parentId.empty()) return true;
        current = FindSceneNodeInline(scene, current->parentId);
    }
    // If we hit maxSteps without reaching a root, the parent chain is cyclic;
    // refuse to draw rather than guessing visibility on a broken graph.
    return current == nullptr;
}

// Collects every visible SpriteRenderer in back-to-front painter's order.
inline std::vector<SpriteDrawItem> CollectVisibleSprites(const SceneDefinition& scene) {
    std::vector<SpriteDrawItem> items;
    for (const auto& node : scene.nodes) {
        if (!IsNodeEffectivelyEnabled(scene, node)) continue;
        for (const auto& component : node.components) {
            if (component.kind == ComponentKind::SpriteRenderer) {
                items.push_back(SpriteDrawItem{&node, &component});
            }
        }
    }
    return items;
}

// Collects visible SpriteRenderer and VideoRenderer layers in painter's order (WE-C4).
inline std::vector<SpriteDrawItem> CollectVisibleDrawableLayers(const SceneDefinition& scene) {
    std::vector<SpriteDrawItem> items;
    for (const auto& node : scene.nodes) {
        if (!IsNodeEffectivelyEnabled(scene, node)) continue;
        for (const auto& component : node.components) {
            if (component.kind == ComponentKind::SpriteRenderer ||
                component.kind == ComponentKind::VideoRenderer) {
                items.push_back(SpriteDrawItem{&node, &component});
            }
        }
    }
    return items;
}

} // namespace whaledesk::content
