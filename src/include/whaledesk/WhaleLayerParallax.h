#pragma once

// Pointer parallax for a scene layer. Depth is in pixels of travel when the
// pointer crosses the whole monitor. Zero depth is a no-op, so scenes that do
// not declare parallaxDepth keep their previous transform.

#include <algorithm>
#include <cmath>

#include "whaledesk/WhaleSceneModel.h"

namespace whaledesk::content {

inline Vec2 ApplyPointerParallax(Vec2 position,
                                 const Vec2& depthPixels,
                                 double pointerX,
                                 double pointerY) noexcept {
    if (!std::isfinite(depthPixels.x) || !std::isfinite(depthPixels.y)) return position;
    if (depthPixels.x == 0.0 && depthPixels.y == 0.0) return position;
    if (!std::isfinite(pointerX) || !std::isfinite(pointerY)) return position;
    const double x = std::clamp(pointerX, 0.0, 1.0) - 0.5;
    const double y = std::clamp(pointerY, 0.0, 1.0) - 0.5;
    position.x += x * depthPixels.x;
    position.y += y * depthPixels.y;
    return position;
}

} // namespace whaledesk::content
