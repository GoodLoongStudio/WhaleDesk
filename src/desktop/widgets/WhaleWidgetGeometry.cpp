#include "whaledesk/WhaleWidgetGeometry.h"

#include <algorithm>
#include <cwchar>

namespace whaledesk::desktop {
namespace {

float SafeAspect(float width, float height) noexcept {
    if (!(width > 0.0f) || !(height > 0.0f)) return 0.0f;
    const float value = width / height;
    return std::isfinite(value) ? value : 0.0f;
}

float ClampFinite(float value, float low, float high) noexcept {
    if (!std::isfinite(value)) return low;
    return std::clamp(value, low, high);
}

} // namespace

WidgetPixelBox ResolveWidgetPixelBox(
    const content::ContentGeometryPolicy& geometry,
    const content::ContentInstance& instance,
    const MonitorPixels& monitor) noexcept {
    WidgetPixelBox box;
    // å±å¹å°ºå¯¸ä¸ä¿¡ä»»:0 æ NaN é½è®©è¿ä¸ªå½æ°åæ"ä»ä¹ä¹ç­ä¸ä¸æ¥",èä¸æ¯è¿åä¸ä¸ª
    // çä¼¼åçãå¶å®ä¼è®©å®¿ä¸»å»ºä¸åºæ¸²æç®æ ççå­ã
    if (!(monitor.width > 0.0f) || !(monitor.height > 0.0f) || !std::isfinite(monitor.width) ||
        !std::isfinite(monitor.height))
        return box;

    // ç¨ç»ä»¶èªå·±å£°æçé£ä¸æ¡£:åºå®å°ºå¯¸æ¶ default å°±æ¯å¯ä¸åè®¸çå°ºå¯¸(resizeAllowed
    // ä¸ºåæ¶ instance å¿é¡»ç­äº default,å¦å ValidateInstance å·²ç»æäº)ã
    float width = instance.width;
    float height = instance.height;
    if (!geometry.resizeAllowed) {
        width = geometry.defaultWidth;
        height = geometry.defaultHeight;
    }
    width = ClampFinite(width, 0.0f, 1.0f);
    height = ClampFinite(height, 0.0f, 1.0f);

    const float pixelWidth = width * monitor.width;
    const float pixelHeight = height * monitor.height;
    box.x = ClampFinite(instance.x, 0.0f, 1.0f) * monitor.width;
    box.y = ClampFinite(instance.y, 0.0f, 1.0f) * monitor.height;
    box.width = pixelWidth;
    box.height = pixelHeight;
    // å¤¹åå±å:ä¼åçä½å®½/é«æ¬èº«,ä½ç½®éè®©ãå®¿ä¸»æ¿è¿ä¸ªæ°å»å»ºæ¸²æç®æ ,
    // ä¸ä¸ªè¶çççå­ä¼è®© UpdateLayeredWindow ç´æ¥å¤±è´¥ã
    if (box.x + box.width > monitor.width) box.x = std::max(0.0f, monitor.width - box.width);
    if (box.y + box.height > monitor.height) box.y = std::max(0.0f, monitor.height - box.height);
    box.aspect = SafeAspect(box.width, box.height);
    box.screenFraction = (pixelWidth * pixelHeight) / (monitor.width * monitor.height);
    return box;
}

WidgetAspectVerdict JudgeWidgetAspect(
    const content::ContentGeometryPolicy& geometry,
    const content::ContentInstance& instance,
    const MonitorPixels& monitor) noexcept {
    WidgetAspectVerdict verdict;
    if (!geometry.aspectRatio.has_value()) {
        // æ²¡å£°æå°±è¯´æ²¡å£°æãä¸é¢ä¸ä¸ªæ°ä¸æ¦è¯»åºæ¥å°±ä¼è¢«å½æ"ç»ä»¶æ¯æ¹ç",
        // è manifest ä¸ä¸ªå­é½æ²¡æ¿è¯ºè¿ã
        verdict.declared = false;
        verdict.declaredAspect = 0.0f;
        verdict.pixelAspect = 0.0f;
        verdict.distortion = 1.0f;
        verdict.exact = true;
        return verdict;
    }
    verdict.declared = true;
    verdict.declaredAspect = *geometry.aspectRatio;
    const auto box = ResolveWidgetPixelBox(geometry, instance, monitor);
    verdict.pixelAspect = box.aspect;
    if (verdict.declaredAspect > 0.0f && verdict.pixelAspect > 0.0f) {
        verdict.distortion = verdict.pixelAspect / verdict.declaredAspect;
        verdict.exact = std::fabs(verdict.pixelAspect - verdict.declaredAspect) <=
                        kWidgetAspectTolerance * std::max(1.0f, verdict.declaredAspect);
    } else {
        verdict.distortion = 1.0f;
        verdict.exact = false;
    }
    return verdict;
}

WidgetAspectVerdict JudgeWidgetAspectOfBox(const WidgetPixelBox& box,
                                           const std::optional<float>& declaredAspect) noexcept {
    WidgetAspectVerdict verdict;
    if (!declaredAspect.has_value()) {
        verdict.declared = false;
        verdict.declaredAspect = 0.0f;
        verdict.pixelAspect = 0.0f;
        verdict.distortion = 1.0f;
        verdict.exact = true;
        return verdict;
    }
    verdict.declared = true;
    verdict.declaredAspect = *declaredAspect;
    // æ¯ä¾ä» width/height ç°ç®,ä¸è¯» box.aspectã
    //
    // box.aspect æ¯ ResolveWidgetPixelBox é¡ºæå¡«çå±ç¤ºå­æ®µ;å®¿ä¸»æ¿å°çå­ä¹åå¯è½æ¹å®
    // (DPIãè¾¹çå¤¹ç´§ãä¿¡ç®±å),èå®æ²¡æä¹å¡è®°å¾åæ­¥é£ä¸ªå­æ®µãç¬¬ä¸çå°±æ¯è¯» box.aspect,
    // äºæ¯"æ height è°å° 24 åç´ "è¿ç§æ¹å¨æ¿å°çè¿æ¯æ§æ¯ä¾çè£å³ ââ èè¿ä¸æ¡æ°å¥½æ¯
    // è¯æ­è¦æ¥çä¿¡æ¯ãWidgetGeometryTest éé£æ¡"çå­ä¸æ¨ç®ä¸åæ¶è£å³è·çå"é®å°çã
    const float width = box.width;
    const float height = box.height;
    verdict.pixelAspect = (width > 0.0f && height > 0.0f) ? width / height : 0.0f;
    if (verdict.declaredAspect > 0.0f && verdict.pixelAspect > 0.0f) {
        verdict.distortion = verdict.pixelAspect / verdict.declaredAspect;
        verdict.exact = std::fabs(verdict.pixelAspect - verdict.declaredAspect) <=
                        kWidgetAspectTolerance * std::max(1.0f, verdict.declaredAspect);
    } else {
        verdict.distortion = 1.0f;
        verdict.exact = false;
    }
    return verdict;
}

WidgetPixelBox FitAspectInside(const WidgetPixelBox& box, float aspect) noexcept {
    WidgetPixelBox fitted = box;
    if (!(aspect > 0.0f) || !std::isfinite(aspect)) return fitted;
    if (!(box.width > 0.0f) || !(box.height > 0.0f)) return fitted;

    const float widthForAspect = box.height * aspect;
    const float heightForAspect = box.width / aspect;
    // åæ´ç´§çé£ä¸ä¸ªæ¹å:åçå¿é¡»å®å¨å¨çå­é,ä¸è®¸è¶åº,ä¹ä¸è®¸è£æåå®¹ã
    if (widthForAspect <= box.width) {
        fitted.width = widthForAspect;
        fitted.height = box.height;
    } else {
        fitted.width = box.width;
        fitted.height = heightForAspect;
    }
    fitted.x = box.x + (box.width - fitted.width) * 0.5f;
    fitted.y = box.y + (box.height - fitted.height) * 0.5f;
    fitted.aspect = SafeAspect(fitted.width, fitted.height);
    fitted.screenFraction = box.screenFraction;
    return fitted;
}

WidgetLayout NormalizeWidgetLayout(const WidgetLayout& layout) noexcept {
    WidgetLayout out;
    // éæéè¾å¥è½å°é»è®¤å¼,èä¸æ¯åæ ·æ¾è¡ãstd::clamp å¯¹ NaN æ¯æç­å½æ°,
    // æä»¥"åå¤¹ç´§"æ¡ä¸ä½å®,å¿é¡»åæ¢æãinf åç(abs(inf) å¤¹ç´§åæ¯æ¬è¯¥æçä¸é,
    // ä½ -inf ä¼å¤¹æ 0ãè®©ç»ä»¶è´´å°å·¦ä¸è§,é£ä¹æ¯ä¸ä¸ªè¯´ä¸éçä½ç½®)ã
    auto finiteOr = [](float value, float fallback) {
        return std::isfinite(value) ? value : fallback;
    };
    out.x = finiteOr(layout.x, kWidgetLayoutDefaultX);
    out.y = finiteOr(layout.y, kWidgetLayoutDefaultY);
    out.width = finiteOr(layout.width, kWidgetLayoutDefaultWidth);
    out.height = finiteOr(layout.height, kWidgetLayoutDefaultHeight);

    out.x = std::clamp(out.x, 0.0f, kWidgetLayoutMaxPosition);
    out.y = std::clamp(out.y, 0.0f, kWidgetLayoutMaxPosition);
    out.width = std::clamp(out.width, kWidgetLayoutMinSize, 1.0f);
    out.height = std::clamp(out.height, kWidgetLayoutMinSize, 1.0f);
    if (out.x + out.width > 1.0f) out.width = 1.0f - out.x;
    if (out.y + out.height > 1.0f) out.height = 1.0f - out.y;
    // è¿é**æ²¡æ**"æååæ width/height å¤¹ä¸æ¬¡ä¸é"ã
    // å®æ¯ä¸å¯è¾¾ç:ä½ç½®å·²è¢«å¤¹å° <= 0.95,äºæ¯ 1.0f - x >= 0.05000001 > 0.05,
    // æ¶è¾¹ä¹åæ¬æ¥å°±ä¸ä¼è·ç ´ä¸éãåå¼æ£æµè¯å®äºè¿ä¸ç¹ ââ æé£è¡å æ,104 é¡¹æ­è¨
    // å¨ç»¿ãä¸è¡æ¡ä¸ä½ä»»ä½äºçä»£ç åªä¼è®©äººä»¥ä¸ºè¿éæ¾ç»åºè¿ 0 å®½çç»ä»¶;
    // è"æ¶è¾¹ä¹åä» >= ä¸é"ç±ä¸é¢é£æ¡éæºéæ · 2000 ä¸ªæ ·æ¬çå¾ªç¯éä½ã
    return out;
}

WidgetLayout MigrateWidgetLayout(const WidgetLayout& old,
                                 float oldScreenAspect,
                                 float newScreenAspect) noexcept {
    // â  åå½ä¸å:è¿ç§»ä¸å¦èµ·ä¸å¥å¤¹ç´§è§å(çç±è§å¤´æä»¶)ã
    const WidgetLayout normalized = NormalizeWidgetLayout(old);
    // æ¹åé½ä¸ç¥éå°±ä¸è¿ç§»ã`!(x > 0)` åæ¶æ¡ä½ 0ãè´æ°ä¸ NaN ââ
    // åæ `x <= 0` ä¼æ¾è¿ NaN(æ¯è¾å¯¹ NaN æå)ã
    if (!std::isfinite(oldScreenAspect) || !(oldScreenAspect > 0.0f)) return normalized;
    if (!std::isfinite(newScreenAspect) || !(newScreenAspect > 0.0f)) return normalized;
    const float ratio = oldScreenAspect / newScreenAspect;
    // ä¸¤ä¸ªæ­£æ°ç¸é¤åªå©ä¸¤ç§åç»æ:ä¸æº¢æ infãä¸æº¢æ 0ãä¸¤ç§é½ç­ä¸åº"å¾åªè¾¹è°"ã
    if (!std::isfinite(ratio) || !(ratio > 0.0f)) return normalized;
    // å¹ç­çæ¾å¼åæ¯ãä¸æ¯æµ®ç¹å·§å:â¡â¢ä¸¤æ­¥æ¯"ä¸­å¿å åä¸ªå®½åååå»",
    // 1e-8 çº§çæ¼ç§»ä¼å¨æ¯æ¬¡åå±ä¸å­æ¡£éç´¯ç§¯ãè§å¤´æä»¶"å¹ç­"é£ä¸æ®µã
    if (ratio == 1.0f) return normalized;

    // â¡ é«åº¦å æ¯ä¸å,å®½åº¦å æ¯ææ¯ä¾ååè°æ´ ââ ä¿ä½åç´ å½¢ç¶ã
    float width = normalized.width * ratio;
    float height = normalized.height;
    // ratio æå¤§æ¶ä¹ç§¯å¯è½ä¸æº¢(å½ä¸åå®½ <= 1,è ratio å¯ä»¥å° ~3e38)ã
    // ä¸æº¢ççå­ä¼è¢«ä¸é¢çç­æ¯ç¼©å°ç®æ 0 å®½,é£æ¶ç»ä»¶ä¼ç´æ¥æ¶å¤±ã
    if (!std::isfinite(width)) width = normalized.width;

    // â£-a ç­æ¯ç¼©å°å°è½æ¾è¿æ¡é¢ãç¼©æ¾å¨å®½é«ä¸ä¹åä¸ä¸ªç³»æ°,äºæ¯ â¡ ä¿ä½çå½¢ç¶ä¸åã
    // åªæå®½åº¦å¯è½éè¦ç¼©:`height` ç´æ¥æ¥èª `NormalizeWidgetLayout`,å·²ç» <= 1ã
    // è¿é**æ²¡æ** `if (height > 1.0f)` è¿ä¸æ¡ ââ å®æ°¸è¿ä¸ºå(åä¸ä¸ä¸ªå½æ°éé£è¡
    // "åå¤¹ä¸æ¬¡ä¸é"çåè:æ¡ä¸ä½ä»»ä½äºçåæ¯åªä¼è®©äººä»¥ä¸ºè¿éåºè¿è¶é«çç»ä»¶)ã
    float shrink = 1.0f;
    if (width > 1.0f) shrink = 1.0f / width;
    width *= shrink;
    height *= shrink;
    // â£-c å°ºå¯¸ä¸éæ¾å¨ç¼©å°ä¹åãåè¿æ¥çè¯,ç¼©è¿å¤´ççå­ä¼ä»¥"ä¸éå®½åº¦"éæ°è¶ç,
    // äºæ¯ x + width <= 1 ä¸ width >= kWidgetLayoutMinSize ä¸¤æ¡ä¸åéäºç¸æã
    width = std::max(width, kWidgetLayoutMinSize);
    height = std::max(height, kWidgetLayoutMinSize);

    // â¢ ä¸­å¿ä¸å¨;â£-b æ»åå±åãwidth/height é½å·² <= 1,æä»¥ clamp çä¸ç
    // `1 - width` ä¸ä¼åæè´æ°ãä¹ä¸ä¼è¶å°ä¸çä¹ä¸ã
    const float centerX = normalized.x + normalized.width * 0.5f;
    const float centerY = normalized.y + normalized.height * 0.5f;
    float x = std::clamp(centerX - width * 0.5f, 0.0f, 1.0f - width);
    float y = std::clamp(centerY - height * 0.5f, 0.0f, 1.0f - height);
    // â¤ ä½ç½®ä¸éä¸ NormalizeWidgetLayout åä¸å£å¾ãè¿ä¸è¡å¨ float ä¸**å¯è¾¾**:
    // å®½åº¦æ°å¥½ç­äºä¸éæ¶ 1.0f - 0.05f = 0.95000005 > 0.95f,æä»¥ä¸ä¸æ­¥çå¤¹ç´§
    // ä¼æ¾è¿ä¸ä¸ªç¥é«äº 0.95 çä½ç½®ãå®åªåä¸å¢,äºæ¯ x + width <= 1 ä»ç¶æç«ã
    if (x > kWidgetLayoutMaxPosition) x = kWidgetLayoutMaxPosition;
    if (y > kWidgetLayoutMaxPosition) y = kWidgetLayoutMaxPosition;

    WidgetLayout out;
    out.x = x;
    out.y = y;
    out.width = width;
    out.height = height;
    return out;
}

std::wstring FormatAspect(float value) noexcept {
    if (!std::isfinite(value)) return L"nan";
    wchar_t buffer[32];
    swprintf(buffer, sizeof(buffer) / sizeof(buffer[0]), L"%.3f", static_cast<double>(value));
    return buffer;
}

} // namespace whaledesk::desktop
