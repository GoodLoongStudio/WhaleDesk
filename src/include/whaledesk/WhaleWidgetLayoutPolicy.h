#pragma once

// Pure-logic desktop widget layout, magnetic snapping, bounded corner-resize,
// and shared NowPlaying transport button geometry (zero Windows headers).

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "whaledesk/WhaleContentModel.h"

namespace whaledesk::desktop {

inline constexpr wchar_t kMediaPrevActionId[] = L"media.prev";
inline constexpr wchar_t kMediaToggleActionId[] = L"media.toggle";
inline constexpr wchar_t kMediaNextActionId[] = L"media.next";

struct WidgetNormRect {
    float x{};
    float y{};
    float width{};
    float height{};
};

struct WidgetSnapConfig {
    float edgeMarginPx{16.0f};
    float edgeSnapThresholdPx{18.0f};
    float siblingGapPx{12.0f};
    float siblingSnapThresholdPx{14.0f};
    float gridStepPx{16.0f};
    bool enableGridSnap{true};
};

struct WidgetSnapResult {
    float x{};
    float y{};
    bool snappedX{};
    bool snappedY{};
};

inline void TrySnapCandidate(float value, float target, float threshold,
                             float* bestValue, float* bestDist, bool* snapped) noexcept {
    if (!std::isfinite(target) || threshold <= 0.0f) return;
    const float dist = std::fabs(value - target);
    if (dist <= threshold && dist < *bestDist) {
        *bestDist = dist;
        *bestValue = target;
        *snapped = true;
    }
}

inline WidgetSnapResult SnapWidgetPosition(
    float rawX,
    float rawY,
    float width,
    float height,
    float monitorWidthPx,
    float monitorHeightPx,
    const std::vector<WidgetNormRect>& siblings,
    const WidgetSnapConfig& config = {}) noexcept {
    WidgetSnapResult result{};
    const float safeW = (std::isfinite(width) && width > 0.0f) ? std::clamp(width, 0.01f, 1.0f) : 0.01f;
    const float safeH = (std::isfinite(height) && height > 0.0f) ? std::clamp(height, 0.01f, 1.0f) : 0.01f;
    const float maxNormX = (std::max)(0.0f, 1.0f - safeW);
    const float maxNormY = (std::max)(0.0f, 1.0f - safeH);
    const float clampedX = std::isfinite(rawX) ? std::clamp(rawX, 0.0f, maxNormX) : 0.0f;
    const float clampedY = std::isfinite(rawY) ? std::clamp(rawY, 0.0f, maxNormY) : 0.0f;

    result.x = clampedX;
    result.y = clampedY;
    if (!std::isfinite(monitorWidthPx) || !std::isfinite(monitorHeightPx) ||
        monitorWidthPx <= 1.0f || monitorHeightPx <= 1.0f) {
        return result;
    }

    const float px = clampedX * monitorWidthPx;
    const float py = clampedY * monitorHeightPx;
    const float pw = safeW * monitorWidthPx;
    const float ph = safeH * monitorHeightPx;
    const float maxPx = (std::max)(0.0f, monitorWidthPx - pw);
    const float maxPy = (std::max)(0.0f, monitorHeightPx - ph);

    float bestX = px;
    float bestXDist = config.edgeSnapThresholdPx + config.siblingSnapThresholdPx + 1.0f;
    bool snappedX = false;

    TrySnapCandidate(px, config.edgeMarginPx, config.edgeSnapThresholdPx, &bestX, &bestXDist, &snappedX);
    TrySnapCandidate(px, monitorWidthPx - config.edgeMarginPx - pw, config.edgeSnapThresholdPx, &bestX, &bestXDist, &snappedX);
    TrySnapCandidate(px, (monitorWidthPx - pw) * 0.5f, config.edgeSnapThresholdPx, &bestX, &bestXDist, &snappedX);

    float bestY = py;
    float bestYDist = config.edgeSnapThresholdPx + config.siblingSnapThresholdPx + 1.0f;
    bool snappedY = false;

    TrySnapCandidate(py, config.edgeMarginPx, config.edgeSnapThresholdPx, &bestY, &bestYDist, &snappedY);
    TrySnapCandidate(py, monitorHeightPx - config.edgeMarginPx - ph, config.edgeSnapThresholdPx, &bestY, &bestYDist, &snappedY);
    TrySnapCandidate(py, (monitorHeightPx - ph) * 0.5f, config.edgeSnapThresholdPx, &bestY, &bestYDist, &snappedY);

    const float verticalPad = config.siblingGapPx * 2.0f;
    const float horizontalPad = config.siblingGapPx * 2.0f;
    for (const auto& sib : siblings) {
        if (!std::isfinite(sib.x) || !std::isfinite(sib.y) ||
            !std::isfinite(sib.width) || !std::isfinite(sib.height) ||
            sib.width <= 0.0f || sib.height <= 0.0f) {
            continue;
        }
        const float sibLeft = sib.x * monitorWidthPx;
        const float sibTop = sib.y * monitorHeightPx;
        const float sibRight = (sib.x + sib.width) * monitorWidthPx;
        const float sibBottom = (sib.y + sib.height) * monitorHeightPx;

        const bool overlapY = (py + ph + verticalPad >= sibTop) && (py <= sibBottom + verticalPad);
        if (overlapY) {
            TrySnapCandidate(px, sibLeft, config.siblingSnapThresholdPx, &bestX, &bestXDist, &snappedX);
            TrySnapCandidate(px, sibRight - pw, config.siblingSnapThresholdPx, &bestX, &bestXDist, &snappedX);
            TrySnapCandidate(px, sibRight + config.siblingGapPx, config.siblingSnapThresholdPx, &bestX, &bestXDist, &snappedX);
            TrySnapCandidate(px, sibLeft - config.siblingGapPx - pw, config.siblingSnapThresholdPx, &bestX, &bestXDist, &snappedX);
        }

        const bool overlapX = (px + pw + horizontalPad >= sibLeft) && (px <= sibRight + horizontalPad);
        if (overlapX) {
            TrySnapCandidate(py, sibTop, config.siblingSnapThresholdPx, &bestY, &bestYDist, &snappedY);
            TrySnapCandidate(py, sibBottom - ph, config.siblingSnapThresholdPx, &bestY, &bestYDist, &snappedY);
            TrySnapCandidate(py, sibBottom + config.siblingGapPx, config.siblingSnapThresholdPx, &bestY, &bestYDist, &snappedY);
            TrySnapCandidate(py, sibTop - config.siblingGapPx - ph, config.siblingSnapThresholdPx, &bestY, &bestYDist, &snappedY);
        }
    }

    if (!snappedX && config.enableGridSnap && std::isfinite(config.gridStepPx) && config.gridStepPx >= 2.0f) {
        bestX = std::round(px / config.gridStepPx) * config.gridStepPx;
        snappedX = true;
    }
    if (!snappedY && config.enableGridSnap && std::isfinite(config.gridStepPx) && config.gridStepPx >= 2.0f) {
        bestY = std::round(py / config.gridStepPx) * config.gridStepPx;
        snappedY = true;
    }

    result.x = std::clamp(std::clamp(bestX, 0.0f, maxPx) / monitorWidthPx, 0.0f, maxNormX);
    result.y = std::clamp(std::clamp(bestY, 0.0f, maxPy) / monitorHeightPx, 0.0f, maxNormY);
    result.snappedX = snappedX;
    result.snappedY = snappedY;
    return result;
}

inline bool HitTestResizeGrip(
    float localX,
    float localY,
    float widthPx,
    float heightPx,
    float gripSizePx = 22.0f) noexcept {
    if (!std::isfinite(localX) || !std::isfinite(localY) ||
        !std::isfinite(widthPx) || !std::isfinite(heightPx) ||
        !std::isfinite(gripSizePx) || gripSizePx <= 0.0f) {
        return false;
    }
    if (widthPx <= gripSizePx || heightPx <= gripSizePx) return false;
    return localX >= widthPx - gripSizePx && localX <= widthPx &&
           localY >= heightPx - gripSizePx && localY <= heightPx;
}

inline WidgetNormRect ComputeResizedWidgetRect(
    const content::ContentGeometryPolicy& policy,
    float startX,
    float startY,
    float startW,
    float startH,
    float deltaW,
    float deltaH) noexcept {
    const WidgetNormRect unchanged{startX, startY, startW, startH};
    if (!policy.resizeAllowed) return unchanged;
    if (!std::isfinite(startX) || !std::isfinite(startY) ||
        !std::isfinite(startW) || !std::isfinite(startH) ||
        !std::isfinite(deltaW) || !std::isfinite(deltaH) ||
        startW <= 0.0f || startH <= 0.0f) {
        return unchanged;
    }

    const float safeX = std::clamp(startX, 0.0f, 1.0f);
    const float safeY = std::clamp(startY, 0.0f, 1.0f);
    const float minW = (std::max)(0.01f, policy.minWidth);
    const float minH = (std::max)(0.01f, policy.minHeight);
    const float maxW = (std::min)(policy.maxWidth, (std::max)(minW, 1.0f - safeX));
    const float maxH = (std::min)(policy.maxHeight, (std::max)(minH, 1.0f - safeY));

    float nextW = std::clamp(startW + deltaW, minW, (std::max)(minW, maxW));
    float nextH = std::clamp(startH + deltaH, minH, (std::max)(minH, maxH));

    if (policy.aspectRatio.has_value() && std::isfinite(*policy.aspectRatio) && *policy.aspectRatio > 0.0f) {
        const float ar = *policy.aspectRatio;
        const float loW = (std::max)(minW, minH * ar);
        const float hiW = (std::min)(maxW, maxH * ar);
        if (loW > hiW + 1e-5f) return unchanged;
        const float drivenW =
            (std::fabs(deltaW) >= std::fabs(deltaH * ar))
                ? (startW + deltaW)
                : ((startH + deltaH) * ar);
        nextW = std::clamp(drivenW, loW, (std::max)(loW, hiW));
        nextH = nextW / ar;
    }

    nextW = std::clamp(nextW, minW, (std::max)(minW, 1.0f - safeX));
    nextH = std::clamp(nextH, minH, (std::max)(minH, 1.0f - safeY));
    return WidgetNormRect{safeX, safeY, nextW, nextH};
}

enum class NowPlayingControl {
    None,
    Previous,
    PlayPause,
    Next,
};

struct NowPlayingButtonCircle {
    float cx{};
    float cy{};
    float radius{};
};

struct NowPlayingButtonLayout {
    bool visible{};
    NowPlayingButtonCircle prev{};
    NowPlayingButtonCircle toggle{};
    NowPlayingButtonCircle next{};
};

inline NowPlayingButtonLayout ComputeNowPlayingButtonLayout(
    float cardWidthDip,
    float cardHeightDip,
    float cardScale) noexcept {
    NowPlayingButtonLayout layout{};
    if (!std::isfinite(cardWidthDip) || !std::isfinite(cardHeightDip) || !std::isfinite(cardScale) ||
        cardWidthDip < 140.0f || cardHeightDip < 72.0f || cardScale <= 0.0f) {
        return layout;
    }
    const float r = std::clamp(13.5f * cardScale, 10.0f, 22.0f);
    const float step = r * 2.55f;
    const float cy = cardHeightDip - 26.0f * cardScale;
    const float rightCx = cardWidthDip - 18.0f * cardScale - r;

    layout.visible = true;
    layout.next = NowPlayingButtonCircle{rightCx, cy, r};
    layout.toggle = NowPlayingButtonCircle{rightCx - step, cy, r * 1.12f};
    layout.prev = NowPlayingButtonCircle{rightCx - step * 2.0f, cy, r};
    return layout;
}

inline NowPlayingControl NowPlayingControlAtPoint(
    float cardWidthDip,
    float cardHeightDip,
    float xDip,
    float yDip,
    float cardScale) noexcept {
    if (!std::isfinite(xDip) || !std::isfinite(yDip)) return NowPlayingControl::None;
    const auto layout = ComputeNowPlayingButtonLayout(cardWidthDip, cardHeightDip, cardScale);
    if (!layout.visible) return NowPlayingControl::None;

    auto hit = [&](const NowPlayingButtonCircle& btn) noexcept {
        const float dx = xDip - btn.cx;
        const float dy = yDip - btn.cy;
        const float r = btn.radius + 3.0f;
        return (dx * dx + dy * dy) <= (r * r);
    };

    if (hit(layout.toggle)) return NowPlayingControl::PlayPause;
    if (hit(layout.prev)) return NowPlayingControl::Previous;
    if (hit(layout.next)) return NowPlayingControl::Next;
    return NowPlayingControl::None;
}

} // namespace whaledesk::desktop
