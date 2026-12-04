#pragma once

// WE-C4: Platform-independent video asset & seamless-loop policy shared across
// VideoWallpaperPlayer, WhaleSceneModel, WhaleSceneD3D11Renderer, backend gap
// reporting, and host GPU routing. Zero Windows headers.

#include "whaledesk/WhaleSceneModel.h"
#include "whaledesk/WhaleSceneSpriteOrder.h"

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <string>
#include <string_view>

namespace whaledesk::content {

inline bool IsSupportedVideoExtension(std::wstring_view path) noexcept {
    const std::size_t dot = path.rfind(L'.');
    if (dot == std::wstring_view::npos || dot + 1 >= path.size()) return false;
    std::wstring ext(path.substr(dot));
    std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(ch));
    });
    return ext == L".mp4" || ext == L".m4v" || ext == L".mov" ||
           ext == L".wmv" || ext == L".webm" || ext == L".mkv" || ext == L".avi";
}

// Computes the target playback timestamp for a video layer given scene time.
inline double ComputeVideoLoopTimestamp(
    double sceneSeconds,
    double durationSeconds,
    double playbackRate,
    bool loop) noexcept {
    if (!std::isfinite(sceneSeconds) || sceneSeconds <= 0.0) return 0.0;
    const double rate = std::isfinite(playbackRate) ? std::clamp(playbackRate, 0.1, 4.0) : 1.0;
    const double scaled = sceneSeconds * rate;
    if (!std::isfinite(durationSeconds) || durationSeconds <= 0.0) return scaled;
    if (!loop) return std::min(scaled, durationSeconds);
    const double wrapped = std::fmod(scaled, durationSeconds);
    return wrapped < 0.0 ? wrapped + durationSeconds : wrapped;
}

// Pre-emptive seamless loop lookahead for MFPlay / EVR players: seeks back to 0
// just before PLAYBACK_ENDED flushes the video presenter, eliminating black flashes.
inline bool ShouldPreemptivelyLoopVideo(
    double positionSeconds,
    double durationSeconds,
    double playbackRate,
    bool looping,
    double elapsedSinceLastLoopMs) noexcept {
    if (!looping) return false;
    if (!std::isfinite(positionSeconds) || !std::isfinite(durationSeconds)) return false;
    if (durationSeconds <= 0.25 || positionSeconds < 0.0) return false;
    if (std::isfinite(elapsedSinceLastLoopMs) && elapsedSinceLastLoopMs >= 0.0 && elapsedSinceLastLoopMs < 300.0)
        return false;
    const double rate = std::isfinite(playbackRate) ? std::clamp(playbackRate, 0.25, 4.0) : 1.0;
    const double lookahead = std::clamp(0.06 * rate, 0.04, 0.25);
    return positionSeconds >= (durationSeconds - lookahead);
}

inline bool SceneUsesVideoRenderer(const SceneDefinition& scene) noexcept {
    for (const auto& node : scene.nodes) {
        if (!IsNodeEffectivelyEnabled(scene, node)) continue;
        for (const auto& component : node.components) {
            if (component.kind == ComponentKind::VideoRenderer) return true;
        }
    }
    return false;
}

} // namespace whaledesk::content
