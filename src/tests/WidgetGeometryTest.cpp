// WPRO-01 ç»ä»¶å ä½:å½ä¸åæ°å¨çå®å±å¹ä¸å°åºæ¯å¤å¤§ã
//
// å¼å¾åç¬æµççç±:geometry å¨ç¨å½ä¸åå,äºæ¯"è¿ä¸ªç»ä»¶æå¤å¤§"å¨å manifest æ¶æ¯
// ç­ä¸ä¸æ¥ç;èäº§åæ­¤åæ²¡æä»»ä½å°æ¹æå®ç®åºæ¥è¿ãæ¬æ¨¡åæå®ç®åºæ¥,äºæ¯
// "manifest æ¿è¯ºæ­£æ¹å½¢çç»ä»¶,å¨ 16:9 å±å¹ä¸å¶å®æ¯ 1.78:1"è¿ä»¶äºå¨æ¬æºå°±è½çè§ã
//
// è¿ééªçæ¯ç®æ¯,ä¸éªæ¸²æ:çæ­£æå®è½å°åç´ è¦æ¹å®¿ä¸»,é£éè¦ Windowsã
#include "whaledesk/DesktopWidgetStore.h"
#include "whaledesk/WhaleWidgetGeometry.h"
#include "whaledesk/WhaleWidgetLayoutPolicy.h"
#include "whaledesk/WhaleContentModel.h"
#include "whaledesk/WidgetTextOverflowPolicy.h"

#include <cmath>
#include <cstdio>
#include <cstddef>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace whaledesk::desktop {
namespace {

int g_failures = 0;
int g_checks = 0;

void Check(bool ok, const std::string& what) {
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::printf("FAIL  %s\n", what.c_str());
    }
}

void CheckNear(float actual, float expected, float tolerance, const std::string& what) {
    ++g_checks;
    if (!(std::fabs(actual - expected) <= tolerance)) {
        ++g_failures;
        std::printf("FAIL  %s (ææ %.6f,å®é %.6f)\n", what.c_str(), expected, actual);
    }
}

using namespace whaledesk::content;
using namespace whaledesk::wallpaper;

// éäº§ååè¡çé£ä¸ä¸ªå®æ¹ç»ä»¶ççå®å½¢ç¶(éä¸ªä» manifest.json ææ¥)ã
ContentDefinition ShippedLike(const char* id, float w, float h, bool resize,
                              const std::optional<float>* aspect) {
    ContentDefinition d;
    for (const char* p = id; *p; ++p) d.id.push_back(static_cast<wchar_t>(*p));
    d.kind = ContentKind::Widget;
    d.runtime = ContentRuntimeKind::Scene;
    d.entry = L"scene.json";
    d.geometry.defaultWidth = w;
    d.geometry.defaultHeight = h;
    d.geometry.resizeAllowed = resize;
    if (!resize) {
        d.geometry.minWidth = w;
        d.geometry.minHeight = h;
        d.geometry.maxWidth = w;
        d.geometry.maxHeight = h;
    }
    if (aspect) d.geometry.aspectRatio = *aspect;
    return d;
}

ContentInstance At(float x, float y, float w, float h) {
    ContentInstance instance;
    instance.instanceId = L"instance://probe";
    instance.definitionId = L"builtin/probe";
    instance.x = x;
    instance.y = y;
    instance.width = w;
    instance.height = h;
    return instance;
}

} // namespace
} // namespace whaledesk

int wmain() {
    using namespace whaledesk;
    using namespace whaledesk::desktop;

    const MonitorPixels fhd{1920.0f, 1080.0f};

    // ---- 1. å½ä¸å â åç´ ,å°±æ¯ç¨æ·çè§çé£ä¸ªæ° ----
    {
        const std::optional<float> square = 1.0f;
        auto clock = ::whaledesk::desktop::ShippedLike("glass-clock", 0.30f, 0.30f, false, &square);
        const auto box = ResolveWidgetPixelBox(clock.geometry, At(0.35f, 0.35f, 0.30f, 0.30f), fhd);
        CheckNear(box.width, 576.0f, 0.001f, "0.30 å®½å¨ 1920 ä¸æ¯ 576 åç´ ");
        CheckNear(box.height, 324.0f, 0.001f, "0.30 é«å¨ 1080 ä¸æ¯ 324 åç´ ");
        CheckNear(box.x, 0.35f * 1920.0f, 0.001f, "x æå±å¹å®½æ¢ç®");
        CheckNear(box.y, 0.35f * 1080.0f, 0.001f, "y æå±å¹é«æ¢ç®");
        CheckNear(box.screenFraction, 576.0f * 324.0f / (1920.0f * 1080.0f), 1e-6f,
                  "å å±æ¯ä¾ä¸åè¾¨çæ å³(0.09)");
        CheckNear(box.screenFraction, 0.09f, 1e-6f, "å å±æ¯ä¾å°±æ¯ 0.09");

        // åä¸ä»½ manifest å¨ 4K ä¸:å å±è¿æ¯ 9%,åç´ åæ 4 åã
        const auto uhd = ResolveWidgetPixelBox(clock.geometry, At(0.35f, 0.35f, 0.30f, 0.30f),
                                               MonitorPixels{3840.0f, 2160.0f});
        CheckNear(uhd.width, 1152.0f, 0.01f, "åä¸ä¸ªå½ä¸åå¼å¨ 4K ä¸æ¯ 1152 åç´ ");
        CheckNear(uhd.screenFraction, box.screenFraction, 1e-6f, "å å±æ¯ä¾ä¸éåè¾¨çå");
    }

    // ---- 2. æ ¸å¿ç¼ºå£:å£°æçå®½é«æ¯å¨ 16:9 ä¸ä¸æç« ----
    {
        const std::optional<float> square = 1.0f;
        auto clock = ::whaledesk::desktop::ShippedLike("glass-clock", 0.30f, 0.30f, false, &square);
        for (const auto& monitor : kReferenceMonitors) {
            const auto verdict =
                JudgeWidgetAspect(clock.geometry, At(0.35f, 0.35f, 0.30f, 0.30f), monitor.pixels);
            (void)verdict;
        }
        const auto verdict = JudgeWidgetAspect(clock.geometry, At(0.35f, 0.35f, 0.30f, 0.30f), fhd);
        Check(verdict.declared, "å£°æäº aspectRatio å°±è¢«çè§");
        CheckNear(verdict.declaredAspect, 1.0f, 0.0f, "å£°æçæ¯ä¾æ¯ 1.0");
        CheckNear(verdict.pixelAspect, 576.0f / 324.0f, 1e-5f, "FHD ä¸å®éæ¯ä¾æ¯ 1.777â¦");
        Check(!verdict.exact, "FHD ä¸ä¸å£°æç 1.0 ä¸ç¸ç­");
        CheckNear(verdict.distortion, (576.0f / 324.0f), 1e-5f, "å¤±çæ¯ 1.78 å(è¢«æå®½)");

        // åªæå¨å±å¹æ¬èº«æ¥è¿ 1:1 æ¶ææç«ã1600Ã1200 â 480Ã360,æ¯ä¾ 1.333,ä»ç¶ä¸æç«ã
        const auto fourByThree = JudgeWidgetAspect(clock.geometry, At(0.0f, 0.0f, 0.30f, 0.30f),
                                                   MonitorPixels{1600.0f, 1200.0f});
        Check(!fourByThree.exact, "4:3 å±å¹ä¸ä¹ä¸æç«(1.33 å¯¹ 1.00)");

        // èè¦è®©å£°ææ°å¥½æç«,å½ä¸åçå¿é¡»æå±å¹æ¯ä¾åè¿æ¥éãè¿æ¯æ¬æ¨¡åæè¯¥éä½ç
        // ä¸æ¡ç­å¼:åç´ å®½é«æ¯ = (å½ä¸åå®½ / å½ä¸åé«) Ã (å±å¹å®½ / å±å¹é«)ã
        // äºæ¯"å£°æ 2.389ãå±å¹ 2.389"è¦éçæ¯ w = h ââ ä¸ä¸ª 1:1 çå½ä¸åç,
        // èä¸æ¯ä¸ä¸ª 21:9 å½¢ç¶çå½ä¸åçãä½èä»¥ä¸ºèªå·±å¨åå½¢ç¶,å¶å®åçæ¯
        // "ç¸å¯¹äºå±å¹çæ¯ä¾",èå½¢ç¶æ¯å®ä¹ä¸å±å¹æ¯ä¾çç»æã
        const std::optional<float> ultrawide = 3440.0f / 1440.0f;
        auto banner = ::whaledesk::desktop::ShippedLike("banner", 0.30f, 0.30f, false, &ultrawide);
        const auto uw = JudgeWidgetAspect(banner.geometry, At(0.0f, 0.0f, 0.30f, 0.30f),
                                          MonitorPixels{3440.0f, 1440.0f});
        Check(uw.exact, "å£°æ 2.389 é 21:9 å±å¹æ¶è¦ w = h,ä¸æ¯ w/h = 2.389");
        CheckNear(uw.distortion, 1.0f, 1e-3f, "ä¸è´æ¶å¤±çä¸º 1");

        // ç­å¼æ¬èº«,å¨ä¸ç§å±å¹ä¸éä¸ªéªã
        for (const auto& monitor : kReferenceMonitors) {
            auto kit = ::whaledesk::desktop::ShippedLike("kit", 0.25f, 0.40f, true, nullptr);
            const auto box = ResolveWidgetPixelBox(kit.geometry, At(0.0f, 0.0f, 0.25f, 0.40f),
                                                   monitor.pixels);
            const float expected = (0.25f / 0.40f) * (monitor.pixels.width / monitor.pixels.height);
            CheckNear(box.aspect, expected, 1e-4f * std::max(1.0f, expected),
                      std::string("åç´ å®½é«æ¯ = (å½ä¸åå®½/é«) Ã (å±å¹å®½/é«),å±å¹ ") +
                          monitor.label);
        }
    }

    // ---- 3. æ²¡å£°æå°±è¯´æ²¡å£°æ ----
    {
        const std::optional<float> none;
        auto free = ::whaledesk::desktop::ShippedLike("free", 0.30f, 0.30f, false, nullptr);
        const auto verdict = JudgeWidgetAspect(free.geometry, At(0.0f, 0.0f, 0.30f, 0.30f), fhd);
        Check(!verdict.declared, "æ²¡å£°æ aspectRatio æ¶ verdict.declared ä¸ºå");
        Check(verdict.exact, "æ²¡å£°ææ¶ä¸å¾æ¥'ä¸ä¸è´'");
        CheckNear(verdict.distortion, 1.0f, 0.0f, "æ²¡å£°ææ¶ä¸å¾æ¥å¤±ç");
    }

    // ---- 4. ä¿¡ç®±å:åçå¿é¡»å¨çå­é,å¹¶ä¸ççä¿ä½æ¯ä¾ ----
    {
        const auto box = ResolveWidgetPixelBox(
            ::whaledesk::desktop::ShippedLike("c", 0.30f, 0.30f, false, nullptr).geometry,
            At(0.0f, 0.0f, 0.30f, 0.30f), fhd);
        const auto fitted = FitAspectInside(box, 1.0f);
        CheckNear(fitted.height, box.height, 1e-4f, "1:1 æ¶è£ä¸æ»¡å®½åº¦,é«åº¦ä¿æ");
        CheckNear(fitted.width, box.height, 1e-4f, "å®½åº¦æ¶å°ä¸é«åº¦ç¸å(324)");
        CheckNear(fitted.aspect, 1.0f, 1e-5f, "åçæ¯ä¾å°±æ¯å£°æå¼");
        CheckNear(fitted.x, box.x + (box.width - fitted.width) * 0.5f, 1e-3f, "æ°´å¹³å±ä¸­çè¾¹");
        CheckNear(fitted.y, box.y, 1e-3f, "é«åº¦æ¹åæ²¡æçè¾¹");
        Check(fitted.x >= box.x && fitted.y >= box.y, "åçä¸è¶åºçå­å·¦ä¸");
        Check(fitted.x + fitted.width <= box.x + box.width + 1e-3f, "åçä¸è¶åºå³è¾¹ç");
        Check(fitted.y + fitted.height <= box.y + box.height + 1e-3f, "åçä¸è¶åºä¸è¾¹ç");

        // åçæ¯åç"æ´ç¦"æ¶(0.5 < 1.778):é«åº¦ç¨æ»¡,å®½åº¦æ¶çª,å·¦å³çè¾¹ã
        const auto tall = FitAspectInside(box, 0.5f);
        CheckNear(tall.height, box.height, 1e-4f, "0.5:1 æ¶è£ä¸æ»¡å®½åº¦,é«åº¦ç¨æ»¡");
        CheckNear(tall.width, box.height * 0.5f, 1e-3f, "å®½åº¦æ¶å°é«åº¦çä¸å(162)");
        CheckNear(tall.aspect, 0.5f, 1e-4f, "åçæ¯ä¾å°±æ¯å£°æå¼");
        CheckNear(tall.x, box.x + (box.width - tall.width) * 0.5f, 1e-3f, "æ°´å¹³å±ä¸­çè¾¹");
        CheckNear(tall.y, box.y, 1e-3f, "é«åº¦æ¹åæ²¡æçè¾¹");

        // åçæ¯åç"æ´æ"æ¶(2.0 > 1.778):å®½åº¦ç¨æ»¡,é«åº¦æ¶çª,ä¸ä¸çè¾¹ã
        const auto wide = FitAspectInside(box, 2.0f);
        CheckNear(wide.width, box.width, 1e-4f, "2:1 æ¶è£ä¸æ»¡é«åº¦,å®½åº¦ç¨æ»¡");
        CheckNear(wide.height, box.width / 2.0f, 1e-3f, "é«åº¦æ¶å°å®½åº¦çä¸å(288)");
        CheckNear(wide.aspect, 2.0f, 1e-4f, "åçæ¯ä¾å°±æ¯å£°æå¼");
        CheckNear(wide.y, box.y + (box.height - wide.height) * 0.5f, 1e-3f, "åç´å±ä¸­çè¾¹");

        // æç«¯æ¯ä¾ä»ç¶åªçè¾¹,ä¸è¶çã
        const auto sliver = FitAspectInside(box, 0.1f);
        CheckNear(sliver.aspect, 0.1f, 1e-4f, "0.1:1 æ¶åçä»æ¯ 0.1");
        Check(sliver.height <= box.height + 1e-3f && sliver.width <= box.width + 1e-3f,
              "åçªä¹ä¸è¶åºçå­");
        CheckNear(sliver.y, box.y, 1e-3f, "ç¦å°æç«¯æ¶ä¸ä¸ä¸çè¾¹(çä¸åºåå®¹æ¥)");

        // éæ³æ¯ä¾ä¸éæ³çå­åæ ·è¿å,ä¸è®¸ NaNã
        const auto bad = FitAspectInside(box, 0.0f);
        CheckNear(bad.width, box.width, 0.0f, "æ¯ä¾ 0 åæ ·è¿å");
        const auto nan = FitAspectInside(box, std::numeric_limits<float>::quiet_NaN());
        CheckNear(nan.width, box.width, 0.0f, "NaN æ¯ä¾åæ ·è¿å");
        WidgetPixelBox empty;
        const auto none = FitAspectInside(empty, 2.0f);
        CheckNear(none.width, 0.0f, 0.0f, "ç©ºçå­ä¸ä¿¡ç®±åä»è¿åç©ºçå­");
    }

    // ---- 5. æç«¯å±å¹ä¸æç«¯è¾å¥ä¸è®¸ NaN ----
    {
        auto d = ::whaledesk::desktop::ShippedLike("d", 0.30f, 0.30f, true, nullptr);
        const MonitorPixels screens[] = {{0.0f, 0.0f},
                                         {1920.0f, 0.0f},
                                         {std::numeric_limits<float>::quiet_NaN(), 1080.0f},
                                         {3840.0f, 2160.0f},
                                         {1080.0f, 1920.0f}};
        for (const auto& screen : screens) {
            const auto box = ResolveWidgetPixelBox(d.geometry, At(0.0f, 0.0f, 0.30f, 0.30f), screen);
            Check(std::isfinite(box.width) && std::isfinite(box.height) && std::isfinite(box.x) &&
                      std::isfinite(box.y) && std::isfinite(box.aspect) &&
                      std::isfinite(box.screenFraction),
                  "ä»»ä½å±å¹å°ºå¯¸é½å¾å°æéçåç´ ç(0Ã0ãåè¾¹ 0ãNaN é½ä¸è®¸)");
        }
        // NaN ä½ç½®ä¸è®¸åæ NaN åæ ã
        const auto nanPos = ResolveWidgetPixelBox(d.geometry, At(1e30f, -1e30f, 0.30f, 0.30f), fhd);
        Check(std::isfinite(nanPos.x) && nanPos.x >= 0.0f, "æ¨ªåæ è¢«å¤¹åå±å");
        Check(nanPos.y == 0.0f, "è´åæ è¢«å¤¹å 0");
        // è¶çççå­å¤¹åå±å,èä¸æ¯è¿åä¸ä¸ªå®¿ä¸»å»ºä¸åºæ¸²æç®æ çå°ºå¯¸ã
        const auto overflow = ResolveWidgetPixelBox(d.geometry, At(0.9f, 0.9f, 0.30f, 0.30f), fhd);
        Check(overflow.x + overflow.width <= 1920.0f + 0.01f, "å³è¾¹çè¶çæ¶ä½ç½®å¤¹å");
        Check(overflow.y + overflow.height <= 1080.0f + 0.01f, "ä¸è¾¹çè¶çæ¶ä½ç½®å¤¹å");
    }

    // ---- 6. åºå®å°ºå¯¸çç»ä»¶å¿½ç¥ instance éé£ä»½(ValidateInstance å·²ä¿è¯å®ä¿©ç¸ç­) ----
    {
        const std::optional<float> none;
        auto fixed = ::whaledesk::desktop::ShippedLike("fixed", 0.30f, 0.30f, false, nullptr);
        const auto box = ResolveWidgetPixelBox(fixed.geometry, At(0.0f, 0.0f, 0.90f, 0.90f), fhd);
        CheckNear(box.width, 576.0f, 0.01f, "åºå®å°ºå¯¸ç»ä»¶ç¨å£°æå¼,ä¸ç¨ instance å¼");
        CheckNear(box.height, 324.0f, 0.01f, "é«åæ ·ç¨å£°æå¼");
    }

    // ---- 7. ç»å®¿ä¸»çéè½½:ç´æ¥åçå®åç´ ç ----
    {
        const std::optional<float> square = 1.0f;
        // ä¸"ä»å½ä¸ååæ¨"å¿é¡»ç»åºåä¸ä¸ªç­æ¡ ââ ä¸¤æ¡è·¯ç®çæ¯åä¸ä»¶äº,
        // åæ­§åªåºæ¥èªå®¿ä¸»çå®ççå­ä¸æ¨ç®ä¸å(èé£æ¬èº«å°±æ¯è¯¥æ¥çä¿¡æ¯)ã
        auto clock = ::whaledesk::desktop::ShippedLike("c", 0.30f, 0.30f, false, &square);
        const auto box = ResolveWidgetPixelBox(clock.geometry, At(0.0f, 0.0f, 0.30f, 0.30f),
                                               MonitorPixels{1920.0f, 1080.0f});
        const auto viaBox = JudgeWidgetAspectOfBox(box, clock.geometry.aspectRatio);
        const auto viaNormalized =
            JudgeWidgetAspect(clock.geometry, At(0.0f, 0.0f, 0.30f, 0.30f),
                              MonitorPixels{1920.0f, 1080.0f});
        Check(viaBox.pixelAspect == viaNormalized.pixelAspect && viaBox.exact == viaNormalized.exact &&
                  viaBox.distortion == viaNormalized.distortion,
              "éè½½ä¸ä»å½ä¸ååæ¨ç»åºä¸è´ç»è®º(åä¸ä¸ªç®æ¯,ä¸¤æ¡å¥å£)");
        Check(!viaBox.exact, "FHD ä¸éè½½ä¹æ¥'ä¸æç«'(576Ã324 å¯¹ 1.0)");
        CheckNear(viaBox.distortion, 1.7778f, 1e-3f, "éè½½æ¥åä¸ä¸ª 1.78 å¤±ç");

        // å®¿ä¸»è¦è½éè¿å®æ¥åº"å®éçå­åæ¨ç®ä¸ä¸æ ·"ã
        WidgetPixelBox clamped = box;
        clamped.height = 300.0f;  // å®¿ä¸»è¦ç´§ä¸æª(DPIãè¾¹çå¤¹ç´§)
        const auto differ = JudgeWidgetAspectOfBox(clamped, square);
        Check(!differ.exact && std::fabs(differ.pixelAspect - viaBox.pixelAspect) > 1e-6f,
              "çå­ä¸æ¨ç®ä¸åæ¶,è£å³è·çå(è¿æ­£æ¯è¯æ­è¦çé£ä¸ªä¿¡æ¯)");

        // æ²¡å£°ææ¶åæ ·ä¸è®¸æ¥'ä¸ä¸è´'ã
        const std::optional<float> none;
        const auto undeclared = JudgeWidgetAspectOfBox(box, none);
        Check(!undeclared.declared && undeclared.exact && undeclared.distortion == 1.0f,
              "éè½½å¨æ²¡å£°ææ¶ä¹ä¸æ¥ä¸ä¸è´");

        // ç©ºçå­ä¸è®¸ NaNã
        WidgetPixelBox empty;
        const auto onEmpty = JudgeWidgetAspectOfBox(empty, square);
        Check(onEmpty.declared && !onEmpty.exact,
              "ç©ºçå­ä¸ä»ç»åºç»è®º(ä¸æç«),èä¸æ¯ NaN");
        Check(std::isfinite(onEmpty.pixelAspect) && onEmpty.pixelAspect == 0.0f,
              "ç©ºçå­çå®éæ¯ä¾æ¯ 0,ä¸æ¯ NaN");
    }

    // ---- 8. FormatAspect:ç»äººççä¸å°æ®µ ----
    {
        Check(FormatAspect(1.7778f) == L"1.778", "1.7778 å°æ 1.778");
        Check(FormatAspect(1.0f) == L"1.000", "1.0 å°æ 1.000(ä¸ 1.778 å¹¶ææ¶æå¯¹å¾é½)");
        Check(FormatAspect(0.0f) == L"0.000", "0 å°æ 0.000");
        Check(FormatAspect(-2.5f) == L"-2.500", "è´æ°ç§å°,ä¸åç»å¯¹å¼");
        Check(FormatAspect(std::numeric_limits<float>::quiet_NaN()) == L"nan", "NaN å°æ nan");
        Check(FormatAspect(std::numeric_limits<float>::infinity()) == L"nan", "inf ä¹å°æ nan");
        // ä¸ä½å°æ°è¶³å¤åè¾¨ 1.778 ä¸ 1.333,ä¹è¶³å¤åè¾¨ 1.000 ä¸ 1.001ã
        Check(FormatAspect(1.0004f) == L"1.000" && FormatAspect(1.0006f) == L"1.001",
              "ä¸ä½å°æ°è½åè¾¨å®¹å·®è¾¹çä¸çå·®å«");
    }

    // ---- 9. æ¡é¢ç»ä»¶å®ä¾å ä½(P0-04 çå½å¨æä¸åé) ----
    {
        // åæå¸¸éæ¬èº«éä½ãå°äºè¿ä¸æ®µ,"å°ºå¯¸ä¸éæ¹æ 0"è¿ç§ç ´åæµä¸åºæ¥ ââ
        // ä¸é¢çæ­è¨æ¿åä¸ä¸ªå¸¸éåæ¯è¾,å¸¸éæ¹æ­è¨ä¹è·çæ¹,äºæ¯æ°¸è¿æç«ã
        CheckNear(kWidgetLayoutMaxPosition, 0.95f, 0.0f, "ä½ç½®ä¸éæ¯ 0.95(ä¸æ¯ 1.0)");
        CheckNear(kWidgetLayoutMinSize, 0.05f, 0.0f, "å°ºå¯¸ä¸éæ¯ 0.05(ä¸æ¯ 0)");
        CheckNear(kWidgetLayoutDefaultX, 0.68f, 0.0f, "é»è®¤ x æ¯ 0.68");
        CheckNear(kWidgetLayoutDefaultY, 0.05f, 0.0f, "é»è®¤ y æ¯ 0.05");
        CheckNear(kWidgetLayoutDefaultWidth, 0.28f, 0.0f, "é»è®¤å®½æ¯ 0.28");
        CheckNear(kWidgetLayoutDefaultHeight, 0.18f, 0.0f, "é»è®¤é«æ¯ 0.18");

        // é»è®¤å¼:ç»æä½çæåé»è®¤å¼ä¸å¸¸éåæº,è¿æ ·"æ°å»ºç»ä»¶è½å¨åªé"æå¯ä¸ç­æ¡ã
        WidgetLayout plain;
        CheckNear(plain.x, 0.68f, 0.0f, "é»è®¤ x ä¸ DesktopWidget ä¸è´");
        CheckNear(plain.y, 0.05f, 0.0f, "é»è®¤ y ä¸è´");
        CheckNear(plain.width, 0.28f, 0.0f, "é»è®¤ width ä¸è´");
        CheckNear(plain.height, 0.18f, 0.0f, "é»è®¤ height ä¸è´");
        const auto untouched = NormalizeWidgetLayout(plain);
        CheckNear(untouched.x, 0.68f, 0.0f, "å½ä¸åä¸å¨åæ³å¼");
        CheckNear(untouched.width, 0.28f, 0.0f, "åæ³å°ºå¯¸ä¸å");

        // è¶çè¢«å¤¹å,èä¸**å¤¹åä¹åä»æ»¡è¶³ x+width<=1**ã
        WidgetLayout bad;
        bad.x = 1.4f;
        bad.y = -3.0f;
        bad.width = 5.0f;
        bad.height = -1.0f;
        const auto clamped = NormalizeWidgetLayout(bad);
        Check(clamped.x >= 0.0f && clamped.x <= kWidgetLayoutMaxPosition, "x å¤¹è¿ [0, 0.95]");
        Check(clamped.y >= 0.0f && clamped.y <= kWidgetLayoutMaxPosition, "y å¤¹è¿ [0, 0.95]");
        Check(clamped.x + clamped.width <= 1.0f, "å¤¹åå x+width<=1(ç»ä»¶ä¸ä¼æ´ä¸ªè½æ¡é¢å¤)");
        Check(clamped.y + clamped.height <= 1.0f, "å¤¹åå y+height<=1");
        Check(clamped.width >= kWidgetLayoutMinSize, "å®½åº¦ä¸å°äºä¸é");
        Check(clamped.height >= kWidgetLayoutMinSize, "é«åº¦ä¸å°äºä¸é");

        // è¾¹çæ°å¥½è´´ä½ 1.0 çæå½¢(0.95 + 0.05):ä¸è®¸å ä¸ºæµ®ç¹è¯¯å·®åæ 1.0000001ã
        WidgetLayout edge;
        edge.x = 0.95f;
        edge.y = 0.95f;
        edge.width = 0.05f;
        edge.height = 0.05f;
        const auto atEdge = NormalizeWidgetLayout(edge);
        Check(atEdge.x + atEdge.width <= 1.0f + 1e-6f, "è´´è¾¹æ¶ x+width ä¸è¶ç");
        Check(atEdge.width >= kWidgetLayoutMinSize - 1e-6f, "è´´è¾¹æ¶å®½åº¦ä¸è·ç ´ä¸é");

        // è¿ä¸æ¹æ¯ä¿®ççå®ç¼ºé·:NaN ä¼è¢« std::clamp åæ ·æ¾è¡ã
        const float nans[] = {std::numeric_limits<float>::quiet_NaN(),
                              -std::numeric_limits<float>::quiet_NaN()};
        const float infs[] = {std::numeric_limits<float>::infinity(),
                              -std::numeric_limits<float>::infinity()};
        for (float nan : nans) {
            for (float inf : infs) {
                WidgetLayout broken;
                broken.x = nan;
                broken.y = inf;
                broken.width = nan;
                broken.height = inf;
                const auto fixed = NormalizeWidgetLayout(broken);
                Check(std::isfinite(fixed.x) && std::isfinite(fixed.y) &&
                          std::isfinite(fixed.width) && std::isfinite(fixed.height),
                      "NaN/inf ä¸å¾æ¢ææéæ°(std::clamp å¯¹ NaN æ¯æç­å½æ°,æ¡ä¸ä½)");
                Check(fixed.x + fixed.width <= 1.0f, "NaN å°ºå¯¸å¤¹ååä¸è¶ç");
                Check(fixed.width >= kWidgetLayoutMinSize, "NaN å°ºå¯¸å¤¹ååä¸å°äºä¸é");
            }
        }
        // åç¬ä¸ä¸ª NaN,å¶ä½æ­£å¸¸:åªæ¢é£ä¸ä¸ªã
        WidgetLayout partial;
        partial.x = 0.3f;
        partial.y = 0.3f;
        partial.width = std::numeric_limits<float>::quiet_NaN();
        partial.height = 0.2f;
        const auto oneFixed = NormalizeWidgetLayout(partial);
        Check(std::isfinite(oneFixed.width) && oneFixed.x == 0.3f && oneFixed.height == 0.2f,
              "åªæ¢åæçé£ä¸ä¸ªå­æ®µ,ä¸çµè¿æ­£å¸¸å­æ®µ");

        // æ°å¥½ 0 ä¸æå°å°ºå¯¸:éæºéæ ·å ä¹äº§ä¸åº**æ­£å¥½** 0(é£æ ·ç ´åå°ºå¯¸ä¸éä¹æµä¸åºæ¥),
        // æä»¥æ¾å¼èµ°ä¸éã0 å®½çç»ä»¶ç¹ä¸ä¸­,èç¨æ·åªä¼ä»¥ä¸º"æ¡é¢å¡äº"ã
        const float zeros[] = {0.0f, 1e-9f, -0.0f, 1e-30f};
        for (float zero : zeros) {
            WidgetLayout collapsed;
            collapsed.x = 0.0f;
            collapsed.y = 0.0f;
            collapsed.width = zero;
            collapsed.height = zero;
            const auto revived = NormalizeWidgetLayout(collapsed);
            Check(revived.width >= kWidgetLayoutMinSize && revived.height >= kWidgetLayoutMinSize,
                  "0 / æå°å°ºå¯¸è¢«æ¬å°ä¸éä¹ä¸(ç¹ä¸ä¸­çç»ä»¶æ¯æ²¡ææ´ç³)");
        }

        // ä¸åé:å¯¹ä¸å¤§æ¹éæºè¾å¥,è¾åºæ°¸è¿æ»¡è¶³å¨é¨åæ¡ãéæºèä¸æ¯ä¸¾å«ä¸ªä¾å­,
        // æ¯å ä¸º"å¤¹ç´§ä¹åä¼ä¸ä¼è·ç ´ä¸é"åå³äºé¡ºåº,èé¡ºåºåªæä¸ä¸ªã
        std::uint32_t seed = 12345;
        auto next = [&seed]() {
            seed = seed * 1664525u + 1013904223u;
            return static_cast<float>(static_cast<std::int32_t>(seed)) / 2147483647.0f;
        };
        for (int i = 0; i < 2000; ++i) {
            WidgetLayout random;
            random.x = next() * 3.0f - 1.0f;
            random.y = next() * 3.0f - 1.0f;
            random.width = next() * 3.0f;
            random.height = next() * 3.0f;
            const auto out = NormalizeWidgetLayout(random);
            if (!(out.x >= 0.0f && out.x <= kWidgetLayoutMaxPosition && out.y >= 0.0f &&
                  out.y <= kWidgetLayoutMaxPosition && out.width >= kWidgetLayoutMinSize &&
                  out.height >= kWidgetLayoutMinSize && out.x + out.width <= 1.0f + 1e-6f &&
                  out.y + out.height <= 1.0f + 1e-6f)) {
                Check(false, "éæºè¾å¥ä¸åæ¡ä¸åéå¨é¨æç«(2000 ä¸ªæ ·æ¬)");
                break;
            }
        }
        Check(true, "éæºè¾å¥ä¸åæ¡ä¸åéå¨é¨æç«(2000 ä¸ªæ ·æ¬)");

        // å¹ç­:å½ä¸åä¸¤æ¬¡ç­äºå½ä¸åä¸æ¬¡ãå®¿ä¸»æ¯æ¬¡ Load/Save é½ä¼è¿ä¸é,
        // ä¸å¹ç­ä¼è®©ç»ä»¶æ¯å­ä¸æ¬¡å°±æªä¸ç¹ã
        WidgetLayout drift;
        drift.x = 0.9f;
        drift.width = 0.4f;
        const auto once = NormalizeWidgetLayout(drift);
        const auto twice = NormalizeWidgetLayout(once);
        Check(once.x == twice.x && once.y == twice.y && once.width == twice.width &&
                  once.height == twice.height,
              "å½ä¸åå¹ç­(å­ä¸¤æ¬¡ä¸è¯¥è®©ç»ä»¶æªå¨)");
    }
    // ---- 10. Native ç»ä»¶å»éé®(P0-04 "æ éå¤å®ä¾") ----
    {
        auto widgetOf = [](DesktopWidgetKind kind, const wchar_t* source, const wchar_t* monitor) {
            DesktopWidget w;
            w.id = L"w";
            w.kind = kind;
            w.source = source;
            w.monitorId = monitor ? std::wstring(monitor) : std::wstring();
            return w;
        };

        // source ä»é¢è®¾è¡¨éå,ä¸åå­é¢é ââ åå­é¢éçæµè¯ä¼å¨è¡¨æ¹åä¹åææå¨ç»¿
        // (å®æ¯çæ ¹æ¬ä¸æ¯è¡¨éçå¼)ãç¬¬ä¸çæå°±åäº native://glass-clock,èè¡¨éæ¯
        // native:glass-clock,äºæ¯ä¸æ¡æ­è¨å¨çº¢ã
        const std::wstring clock = NativePresetSource(NativeWidgetPreset::GlassClock);
        const std::wstring weather = NativePresetSource(NativeWidgetPreset::WeatherGlass);
        Check(!clock.empty(), "é¢è®¾è¡¨éççæ GlassClock(å¦åä¸é¢å¨æ¯ç©ºæ­è¨)");

        // åä¸ä¸ª presetãç©º monitorId(ä¸»æ¾ç¤ºå¨):é£å°±æ¯åä¸ä¸ªå®ä¾ã
        const auto a = widgetOf(DesktopWidgetKind::Native, clock.c_str(), nullptr);
        const auto b = widgetOf(DesktopWidgetKind::Native, clock.c_str(), nullptr);
        Check(SameNativeSingleton(a, b), "å preset åä¸»æ¾ç¤ºå¨å¤ä¸ºåä¸ä¸ªå®ä¾");
        Check(!NativeSingletonKey(a).empty(), "Native é¢è®¾åä¸å»é(é®éç©º)");

        // åä¸ä¸ª presetãä¸åæ¾ç¤ºå¨:åè®¸åæ¾ä¸ä¸ªãå¤æ¾ç¤ºå¨ç¨æ·ææçè¡ä¸º,
        // å»éé®éå¸¦ä¸ monitorId å°±æ¯ä¸ºäºå®ã
        const auto other = widgetOf(DesktopWidgetKind::Native, clock.c_str(), L"monitor-2");
        Check(!SameNativeSingleton(a, other), "å preset ä¸åæ¾ç¤ºå¨ä¸ç®éå¤(å¤å±åæ¾ä¸ä¸ª)");

        // å¤§å°åä¸ææ:monitorId çééè·¯å¾ä¸å,åä¸ä¸ªç©çå±å¯è½è¢«æ¼æä¸¤ç§åæ³ã
        const auto upper = widgetOf(DesktopWidgetKind::Native, clock.c_str(), L"MONITOR-2");
        const auto lower = widgetOf(DesktopWidgetKind::Native, clock.c_str(), L"monitor-2");
        Check(SameNativeSingleton(upper, lower), "monitorId å¤§å°åä¸ææ(ééè·¯å¾ä¸ä¸è´)");

        // source æ¬èº«ä¹å¤§å°åä¸ææã
        const auto shouty = widgetOf(DesktopWidgetKind::Native, L"NATIVE:GLASS-CLOCK", nullptr);
        Check(SameNativeSingleton(a, shouty), "source å¤§å°åä¸ææ(é¢è®¾æ¥æ¾æ¬æ¥å°±ä¸åºå)");

        // ä¸å preset:æ°¸è¿ä¸éå¤ã
        const auto otherPreset = widgetOf(DesktopWidgetKind::Native, weather.c_str(), nullptr);
        Check(!SameNativeSingleton(a, otherPreset), "ä¸å preset ä¸éå¤");

        // Content ç»ä»¶åè®¸åä¸å®ä¹å¤å¼:ä¸åå±å¹åæ¾ä¸ä¸ªå¤©æ°ç»ä»¶æ¯æ­£å¸¸ç¨æ³ã
        const auto contentA = widgetOf(DesktopWidgetKind::Content, L"content:com.goodloong.weather", nullptr);
        const auto contentB = widgetOf(DesktopWidgetKind::Content, L"content:com.goodloong.weather", nullptr);
        Check(NativeSingletonKey(contentA).empty(), "Content ç»ä»¶é®ä¸ºç©º(ä¸åä¸å»é)");
        Check(!SameNativeSingleton(contentA, contentB), "åä¸å®ä¹ç Content ç»ä»¶å¯ä»¥å¤å¼");
        Check(!SameNativeSingleton(contentA, a), "Content ä¸ Native ä¹é´ä¸ææéå¤");

        // Unknown ä¸ç©º source:ä¸åä¸å»é,ä¹ä¸è®¸å´©ã
        const auto unknown = widgetOf(DesktopWidgetKind::Unknown, L"", nullptr);
        Check(!SameNativeSingleton(unknown, unknown), "Unknown ç±»åä¸åä¸å»é");
        const auto emptySource = widgetOf(DesktopWidgetKind::Native, L"", nullptr);
        Check(!SameNativeSingleton(emptySource, emptySource), "ç©º source ä¸åä¸å»é");
    }


    // ---- 11. é¿ææ¬ / æº¢åºç­ç¥(å­ç¬¦å®½åº¦ç±è°ç¨æ¹æ³¨å¥) ----
    //
    // è¿ä¸ç»éªçæ¯"æ­è¡ç­ç¥æ¬èº«",ä¸æ¯"å­ä½æ¥åçå­å®½å¯¹ä¸å¯¹" ââ åèè¦å­ä½ä¸ DPI,
    // æ¬æºæ¿ä¸å°ãå®½åº¦è¡¨ç±æµè¯èªå·±ç»,äºæ¯åä¸æ®µææ¬è½æä¸¤å¥å®½åº¦æ­åºä¸¤ç§è¡æ°ã
    {
        // ASCII/è¥¿æ 10 åä½ãCJK 20 åä½ãå¨è§æ°å¥½æ¯åè§çä¸¤åæ¯å¸¸è§è¿ä¼¼å¼,
        // è¿éåå®ä¸æ¯ä¸ºäºç²¾ç¡®,æ¯ä¸ºäºè®©"éä¸ªç åç´¯å "è¿ä»¶äºæå¯è¯»çæ°å­ã
        auto monospace = [](wchar_t ch) -> float {
            return (ch >= 0x2E80 && ch <= 0x9FFF) ? 20.0f : 10.0f;
        };

        Check(kTextOverflowEllipsis == L'\u2026', "çç¥å·æ¯åä¸ª U+2026,ä¸æ¯ä¸ä¸ª ASCII ç¹");

        // ç­ææ¬:ä¸è¡,ä¸æªæ­ã
        {
            WrapInput in;
            in.text = L"abc";
            in.maxWidth = 100.0f;
            in.maxLines = 3;
            const auto wrapped = WrapText(in, monospace);
            Check(wrapped.lines.size() == 1, "ç­ææ¬åªäº§åºä¸è¡");
            Check(!wrapped.lines.empty() && wrapped.lines[0] == L"abc", "ç­ææ¬åæ ·ä¿ç");
            Check(!wrapped.truncated, "æ¾å¾ä¸å°±ä¸è®¸æ æªæ­");
        }

        // æ°å¥½è¾¹ç:5 ä¸ªåè§å­ = 50 åä½ã
        {
            WrapInput exact;
            exact.text = L"abcde";
            exact.maxLines = 4;
            exact.maxWidth = 50.0f;
            const auto fits = WrapText(exact, monospace);
            Check(fits.lines.size() == 1 && !fits.truncated, "æ°å¥½ç­äºæå¤§å®½åº¦ç®æ¾å¾ä¸(<= ä¸æ¯ <)");

            exact.maxWidth = 49.9f;
            const auto breaks = WrapText(exact, monospace);
            Check(breaks.lines.size() == 2, "å·®ä¸ä¸ªåä½å°±è¦æ­è¡");
            Check(breaks.lines.size() == 2 && breaks.lines[0] == L"abcd", "æ­è¡è½å¨ç¬¬ 5 ä¸ªå­ä¹å");
            Check(breaks.lines.size() == 2 && breaks.lines[1] == L"e", "å©ä¸çå­è¿ç¬¬äºè¡");
        }

        // è¶å®½æ¢è¡:10 ä¸ªå­ãæ¯è¡ 3 ä¸ªã
        {
            WrapInput in;
            in.text = L"abcdefghij";
            in.maxWidth = 30.0f;
            in.maxLines = 10;
            const auto wrapped = WrapText(in, monospace);
            Check(wrapped.lines.size() == 4, "10 ä¸ªå­æ 3 ä¸ªä¸è¡æ­æ 4 è¡");
            Check(!wrapped.lines.empty() && wrapped.lines[0] == L"abc", "ç¬¬ä¸è¡æ¯ abc");
            Check(wrapped.lines.size() == 4 && wrapped.lines[3] == L"j", "æåä¸è¡åªå© j");
            Check(!wrapped.truncated, "è¡æ°å¤å°±ä¸è®¸æ æªæ­");
        }

        // åä¸ä»½ææ¬ãåªç» 2 è¡:æåä¸è¡å çç¥å·,èçç¥å·èªå·±ä¹è¦å å®½åº¦ã
        {
            WrapInput in;
            in.text = L"abcdefghij";
            in.maxWidth = 30.0f;
            in.maxLines = 2;
            const auto wrapped = WrapText(in, monospace);
            Check(wrapped.truncated, "è¶è¿ maxLines å¿é¡»æ æªæ­");
            Check(wrapped.lines.size() == 2, "æªæ­æ¶è¡æ°æ°å¥½ç­äº maxLines");
            Check(!wrapped.lines.empty() && wrapped.lines[0] == L"abc", "è¢«ä¿ä½çç¬¬ä¸è¡ä¸å");
            // 30 åä½é "def" å·²å æ»¡,æ¾ä¸ä¸çç¥å·,äºæ¯è£å° "de" + "â¦" = 30ã
            Check(wrapped.lines.size() == 2 && wrapped.lines[1] == std::wstring(L"de") + kTextOverflowEllipsis,
                  "æåä¸è¡è£å°åå¥½è½å®¹çº³çç¥å·");
            Check(wrapped.lines.size() == 2 && !wrapped.lines[1].empty() &&
                      wrapped.lines[1].back() == kTextOverflowEllipsis,
                  "æåä¸è¡ä»¥çç¥å·ç»å°¾");
        }

        // ç©ºä¸²:æ²¡æè¡,ä¹ä¸ç®æªæ­(ä¸æ¯"ä¸è¡ç©ºä¸²")ã
        {
            WrapInput in;
            in.maxWidth = 100.0f;
            in.maxLines = 3;
            const auto wrapped = WrapText(in, monospace);
            Check(wrapped.lines.empty(), "ç©ºä¸²äº§åºé¶è¡,ä¸æ¯ä¸è¡ç©ºä¸²");
            Check(!wrapped.truncated, "ç©ºä¸²ä¸ç®æªæ­");
        }

        // éåé¢ç®:éæéæ <= 0 çå®½åº¦ãä»¥å maxLines == 0ã
        {
            WrapInput in;
            in.text = L"abc";
            in.maxLines = 3;
            const float budgets[] = {0.0f, -5.5f, std::numeric_limits<float>::quiet_NaN(),
                                     std::numeric_limits<float>::infinity()};
            for (float budget : budgets) {
                in.maxWidth = budget;
                const auto wrapped = WrapText(in, monospace);
                Check(wrapped.lines.empty(), "éåå®½åº¦:ä¸è¡ä¹ä¸äº§åº(ä¸æ¿è°ç¨æ¹çè¡æ°)");
                Check(wrapped.truncated, "éåå®½åº¦:æææ¬æ²¡ç»åºæ¥,å°±æ¯æªæ­");
            }
            in.maxWidth = 100.0f;
            in.maxLines = 0;
            const auto zeroLines = WrapText(in, monospace);
            Check(zeroLines.lines.empty() && zeroLines.truncated, "maxLines=0 åæ ·ä¸äº§åºä¸æ æªæ­");
        }

        // ä¸­è±æ··æ:å¨è§å ä¸¤åå®½åº¦è¿ä»¶äºå¿é¡»ççç¨ä¸ã
        {
            WrapInput mixed;
            // æ¸©åº¦25åº¦(å¨è§ 20 + å¨è§ 20 + åè§ 10 + åè§ 10 + å¨è§ 20 = 80)
            mixed.text = std::wstring(L"\u6E29\u5EA6") + L"25" + L"\u5EA6";
            mixed.maxWidth = 50.0f;
            mixed.maxLines = 5;
            const auto wrapped = WrapText(mixed, monospace);
            Check(wrapped.lines.size() == 2, "ä¸­è±æ··ææéä¸ªç åç´¯å ,æ­æ 2 è¡");
            Check(!wrapped.lines.empty() && wrapped.lines[0] == std::wstring(L"\u6E29\u5EA6") + L"2",
                  "ç¬¬ä¸è¡åæä¸¤ä¸ªå¨è§å­å ä¸ä¸ªæ°å­,åå¥½ 50");
            Check(wrapped.lines.size() == 2 && wrapped.lines[1] == std::wstring(L"5") + L"\u5EA6",
                  "ç¬¬äºè¡æ¯å©ä¸çæ°å­ä¸å¨è§å­");
            Check(!wrapped.truncated, "æ··æä¸æªæ­");

            WrapInput allWide;
            allWide.text = std::wstring(L"\u6E29\u5EA6\u5EA6\u6E29");  // æ¸©åº¦åº¦æ¸©,4 ä¸ªå¨è§
            allWide.maxWidth = 40.0f;
            allWide.maxLines = 10;
            const auto cjk = WrapText(allWide, monospace);
            Check(cjk.lines.size() == 2, "4 ä¸ªå¨è§å­ãå®½åº¦ 40:æ¯è¡ 2 ä¸ª(å¨è§ççæä¸¤åç®)");
        }

        // æ¢ä¸å¼ å®½åº¦è¡¨,åä¸æ®µææ¬å¿é¡»æ­åºä¸åçè¡æ° ââ æ³¨å¥çççæã
        {
            WrapInput in;
            in.text = L"abcdefgh";
            in.maxWidth = 40.0f;
            in.maxLines = 10;
            const auto perHalf = WrapText(in, [](wchar_t) { return 10.0f; });
            const auto perFull = WrapText(in, [](wchar_t) { return 20.0f; });
            Check(perHalf.lines.size() == 2, "æ 10 åä½/å­æ­æ 2 è¡");
            Check(perFull.lines.size() == 4, "æ 20 åä½/å­æ­æ 4 è¡");
            Check(perHalf.lines.size() != perFull.lines.size(),
                  "åä¸æ®µææ¬ãåä¸å®½åº¦,æ¢å®½åº¦è¡¨å°±æ¢æ­è¡(æ³¨å¥çæ)");
        }

        // åä¸ªå­å½¢æ¯æ´è¡è¿å®½:å®èªå·±å ä¸è¡,èä¸æ¯è¢«ä¸¢æã
        {
            WrapInput in;
            in.text = L"ab";
            in.maxWidth = 5.0f;
            in.maxLines = 4;
            const auto wrapped = WrapText(in, monospace);
            Check(wrapped.lines.size() == 2, "å­å½¢æ¯æ´è¡å®½æ¶åå ä¸è¡,èä¸æ¯ä¸¢æ");
            Check(wrapped.lines.size() == 2 && wrapped.lines[0] == L"a" && wrapped.lines[1] == L"b",
                  "ä¸¤ä¸ªè¶å®½å­å½¢åå ä¸è¡");
            Check(!wrapped.truncated, "è¿ä¸æ¯æªæ­(åå®¹ä¸ä¸ªæ²¡å°)");
        }

        // æ²¡æå®½åº¦åè°:æ 0 å®½åº¦å¤ç,äºæ¯å¨é¨è½å¨ä¸è¡ ââ ä¸å­ç©ºåå­ç¬¦ã
        {
            WrapInput in;
            in.text = L"abc";
            in.maxWidth = 1.0f;
            in.maxLines = 2;
            const auto wrapped = WrapText(in, CharWidthFn{});
            Check(wrapped.lines.size() == 1, "æ²¡æå®½åº¦åè°æ¶æ 0 å®½åº¦å¤ç,å¨é¨è½å¨ä¸è¡");
            Check(!wrapped.truncated, "0 å®½åº¦ä¸æææªæ­");
        }

        // åè°è¿å NaN/è´æ°:åæ ·æ 0 å¤ç,ä¸è®¸ poison ç´¯å ã
        {
            WrapInput in;
            in.text = L"abc";
            in.maxWidth = 25.0f;
            in.maxLines = 5;
            const auto wrapped = WrapText(
                in, [](wchar_t) { return std::numeric_limits<float>::quiet_NaN(); });
            Check(wrapped.lines.size() == 1, "åè°ç» NaN å®½åº¦æ¶æ 0 å¤ç,ç´¯å ä¸è¢«æ±¡æ");
            std::wstring joined;
            for (const auto& line : wrapped.lines) joined += line;
            Check(joined == in.text, "NaN å®½åº¦ä¸åå­ç¬¦(ææ¬åæ ·ä¿ç)");
        }

        // åç©ºæ´èªæ£:ååæç¥ä¼æªæ­çè¾å¥ç¡®è®¤å¤å®ççä¼å¨,åååæ³è¾å¥ç¡®è®¤å®
        // ä¸ä¼è¯¯å¤ãå°äºåä¸å,"æ°¸è¿è¿å truncated=true"ä¹è½è¿;å°äºåä¸å,
        // "æ°¸è¿è¿å false"åæ ·è½å¨ç»¿ã
        {
            auto endsWithEllipsis = [](const std::wstring& line) {
                return !line.empty() && line.back() == kTextOverflowEllipsis;
            };
            WrapInput mustTruncate;
            mustTruncate.text = L"abcdefghijklmnop";
            mustTruncate.maxWidth = 30.0f;
            mustTruncate.maxLines = 1;
            const auto cut = WrapText(mustTruncate, monospace);
            Check(cut.truncated, "èªæ£â :æç¥æ¾ä¸ä¸(1 è¡è£ 16 ä¸ªå­)å¿é¡»æ æªæ­");
            Check(cut.lines.size() == 1 && endsWithEllipsis(cut.lines[0]),
                  "èªæ£â :æªæ­çé£ä¸è¡ä»¥çç¥å·ç»å°¾");

            WrapInput mustFit;
            mustFit.text = L"abc";
            mustFit.maxWidth = 1000.0f;
            mustFit.maxLines = 5;
            const auto intact = WrapText(mustFit, monospace);
            Check(!intact.truncated, "èªæ£â¡:æ¾å¾ä¸å¿é¡»ä¸æ æªæ­(é²'æ°¸è¿è¿å true')");
            bool sawEllipsis = false;
            for (const auto& line : intact.lines) sawEllipsis = sawEllipsis || endsWithEllipsis(line);
            Check(!sawEllipsis, "èªæ£â¡:æ²¡æªæ­æ¶ä¸è®¸åºç°çç¥å·");
        }

        // ä¸åé:è¡æ°ä¸è¶ä¸éãæ²¡æç©ºè¡ãä¸æªæ­æ¶å­ç¬¦ä¸ä¸ªä¸ä¸¢ãå®½åº¦Ãè¡æ°ç»å
        // éºå¼éª,å ä¸º"å°ä¸ä¸ªå­/å¤ä¸è¡"åå³äºæ­è¡é¡ºåº,èé¡ºåºåªæä¸æ¡ã
        {
            const float widths[] = {0.5f, 7.0f, 30.0f, 1000.0f};
            const std::size_t caps[] = {1, 2, 3, 100};
            const std::wstring corpus = std::wstring(L"abc") + L"\u6E29\u5EA6" + L"de";
            bool ok = true;
            for (float width : widths) {
                for (std::size_t cap : caps) {
                    WrapInput in;
                    in.text = corpus;
                    in.maxWidth = width;
                    in.maxLines = cap;
                    const auto wrapped = WrapText(in, monospace);
                    if (wrapped.lines.size() > cap) ok = false;
                    for (const auto& line : wrapped.lines) {
                        if (line.empty()) ok = false;
                    }
                    if (wrapped.truncated && wrapped.lines.size() != cap) ok = false;
                    if (!wrapped.truncated) {
                        std::wstring joined;
                        for (const auto& line : wrapped.lines) joined += line;
                        if (joined != corpus) ok = false;
                    }
                }
            }
            Check(ok, "16 ç»å®½åº¦Ãè¡æ°:è¡æ°ä¸è¶ä¸éãæ ç©ºè¡ãä¸æªæ­æ¶å­ç¬¦ä¸ä¸ªä¸ä¸¢");
        }
    }

    // ---- 12. åå°ºå¯¸è¿ç§»å ä½(å±å¹é¿å®½æ¯åå â å ä½æä¹è·çèµ°) ----
    {
        // å¹ç­:æ¯ä¾æ²¡åæ¶ç»æ**éä½**ç­äºå½ä¸åãå®¿ä¸»æ¯æ¬¡åå±ä¸å­æ¡£é½ä¼è·ä¸é,
        // 1e-8 çº§æ¼ç§»åæ¬¡çä¸åºæ¥,ä½æ¯æ¬¡å­æ¡£é½å¸¦ä¸å®å°±çå¾åºæ¥ã
        {
            WidgetLayout messy;
            messy.x = 0.9f;
            messy.y = 0.9f;
            messy.width = 0.5f;
            messy.height = 0.5f;
            const auto normalized = NormalizeWidgetLayout(messy);
            const auto sameAspect = MigrateWidgetLayout(messy, 1.7778f, 1.7778f);
            Check(sameAspect.x == normalized.x && sameAspect.y == normalized.y &&
                      sameAspect.width == normalized.width && sameAspect.height == normalized.height,
                  "åæ¯ä¾è¿ç§»éä½ç­äºå½ä¸å(å¹ç­,ä¸çæµ®ç¹æ¼ç§»)");
        }

        // å®½å± â çªå±:ä¸­å¿ä¸å¨ãé«åº¦å æ¯ä¸åãåç´ å½¢ç¶ä¸åã
        {
            WidgetLayout installed;
            installed.x = 0.30f;
            installed.y = 0.30f;
            installed.width = 0.28f;
            installed.height = 0.18f;
            const float ultrawide = 3440.0f / 1440.0f;  // 21:9
            const float fhd = 1920.0f / 1080.0f;        // 16:9
            const auto moved = MigrateWidgetLayout(installed, ultrawide, fhd);
            CheckNear(moved.x + moved.width * 0.5f, installed.x + installed.width * 0.5f, 1e-5f,
                      "å®½å±âçªå±:ä¸­å¿æ¨ªåæ ä¸å¨");
            CheckNear(moved.y + moved.height * 0.5f, installed.y + installed.height * 0.5f, 1e-5f,
                      "ä¸­å¿çºµåæ ä¸å¨");
            CheckNear(moved.height, installed.height, 1e-6f, "é«åº¦å æ¯ä¸å(è¿ç§»åªè°å®½åº¦)");
            // æ´ä¸ªå½æ°ççç±:åç´ å½¢ç¶ = (w/h) Ã å±å¹æ¯ä¾,è¿ç§»ååç¸ç­ã
            const float before = (installed.width / installed.height) * ultrawide;
            const float after = (moved.width / moved.height) * fhd;
            CheckNear(after, before, 1e-5f, "åç´ å½¢ç¶ä¸å:(w/h)Ãå±å¹æ¯ä¾ è¿ç§»ååç¸ç­");
            CheckNear(moved.width, installed.width * (ultrawide / fhd), 1e-5f,
                      "å®½åº¦å æ¯ææ°æ§æ¯ä¾ååè°æ´");
        }

        // é å³ä¸è§çç»ä»¶è¿å°æ´çªçå±:å®½åº¦å æ¯åå¤§,å¿é¡»è¢«å¤¹å [0,1]ã
        {
            WidgetLayout corner;
            corner.x = 0.80f;
            corner.y = 0.85f;
            corner.width = 0.15f;
            corner.height = 0.10f;
            const auto squeezed = MigrateWidgetLayout(corner, 1.0f, 0.5625f);  // 1:1 â 9:16
            Check(squeezed.x + squeezed.width <= 1.0f + 1e-6f, "å¤¹åå x+width<=1");
            Check(squeezed.y + squeezed.height <= 1.0f + 1e-6f, "å¤¹åå y+height<=1");
            Check(squeezed.x >= 0.0f && squeezed.y >= 0.0f, "å¤¹ååä» >= 0");
            Check(squeezed.width >= kWidgetLayoutMinSize && squeezed.height >= kWidgetLayoutMinSize,
                  "å¤¹ååä»ä¸å°äºå°ºå¯¸ä¸é");
            Check(squeezed.x <= kWidgetLayoutMaxPosition && squeezed.y <= kWidgetLayoutMaxPosition,
                  "å¤¹ååä»ä¸è¶è¿ä½ç½®ä¸é");
            CheckNear(squeezed.height, corner.height, 1e-6f, "è¢«å¤¹åæ¶é«åº¦å æ¯ä»ç¶ä¿æ");
        }

        // å­ä¸ªæç«¯æ¯ä¾:åæ¡ä¸åéé½å¾æç«,èä¸ä¸è®¸åºç° NaNã
        {
            WidgetLayout probe;
            probe.x = 0.5f;
            probe.y = 0.5f;
            probe.width = 0.30f;
            probe.height = 0.20f;
            const float targets[] = {1e-6f, 1e-3f, 0.1f, 10.0f, 1e3f, 1e6f};
            bool ok = true;
            for (float target : targets) {
                const auto out = MigrateWidgetLayout(probe, 1.7778f, target);
                if (!(std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.width) &&
                      std::isfinite(out.height)))
                    ok = false;
                if (!(out.x >= 0.0f && out.y >= 0.0f && out.x + out.width <= 1.0f + 1e-6f &&
                      out.y + out.height <= 1.0f + 1e-6f))
                    ok = false;
                if (!(out.width >= kWidgetLayoutMinSize && out.height >= kWidgetLayoutMinSize))
                    ok = false;
                if (!(out.width <= 1.0f && out.height <= 1.0f)) ok = false;
                if (!(out.x <= kWidgetLayoutMaxPosition && out.y <= kWidgetLayoutMaxPosition)) ok = false;
            }
            Check(ok, "å­ä¸ªæç«¯å±å¹æ¯ä¾:åæ¡ä¸åéä»ç¶æç«,ä¸ä¸åºç° NaN");
        }

        // éæ³ aspect:è¿å¾åªè¿ç§»é½ä¸ç¥é,åªè½åæ ·è¿åå½ä¸ååçå¥åã
        {
            WidgetLayout probe;
            probe.x = 0.30f;
            probe.y = 0.25f;
            probe.width = 0.30f;
            probe.height = 0.20f;
            const auto normalized = NormalizeWidgetLayout(probe);
            auto unchanged = [&normalized](const WidgetLayout& out) {
                return out.x == normalized.x && out.y == normalized.y &&
                       out.width == normalized.width && out.height == normalized.height;
            };
            const float bad[] = {0.0f, -1.5f, -0.0f};
            bool allSame = true;
            for (float aspect : bad) {
                if (!unchanged(MigrateWidgetLayout(probe, aspect, 1.7778f))) allSame = false;
                if (!unchanged(MigrateWidgetLayout(probe, 1.7778f, aspect))) allSame = false;
            }
            Check(allSame, "éæ³(<=0)aspect åæ ·è¿åå½ä¸åç»æ:ä¸ç¥éå¾åªè¿ç§»å°±ä¸è¿ç§»");
            Check(unchanged(MigrateWidgetLayout(probe, 1.7778f,
                                                std::numeric_limits<float>::quiet_NaN())),
                  "NaN aspect åæ ·åæ ·è¿å");
            Check(unchanged(MigrateWidgetLayout(probe, std::numeric_limits<float>::infinity(), 1.7778f)),
                  "inf aspect åæ ·åæ ·è¿å");
        }

        // NaN/inf å ä½:è¿ç§»åä»å¿é¡»æ¯æéæ°ãä»ä¸è¶çã
        {
            WidgetLayout broken;
            broken.x = std::numeric_limits<float>::quiet_NaN();
            broken.y = 0.2f;
            broken.width = std::numeric_limits<float>::infinity();
            broken.height = 0.3f;
            const auto out = MigrateWidgetLayout(broken, 1.7778f, 3.5556f);
            Check(std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.width) &&
                      std::isfinite(out.height),
                  "NaN/inf å ä½è¿ç§»åä»æ¯æéæ°");
            Check(out.x + out.width <= 1.0f + 1e-6f && out.y + out.height <= 1.0f + 1e-6f,
                  "åå ä½è¿ç§»åä»ä¸è¶ç");
        }

        // å®½åº¦ç¼©å°ä¸éä»¥ä¸:æ¬åä¸é,èä¸æ¯äº¤åºä¸ä¸ªç¹ä¸ä¸­çç»ä»¶ã
        {
            WidgetLayout tiny;
            tiny.x = 0.2f;
            tiny.y = 0.2f;
            tiny.width = 0.06f;
            tiny.height = 0.06f;
            const auto shrunk = MigrateWidgetLayout(tiny, 0.1f, 10.0f);  // æ¯ä¾ 0.01
            CheckNear(shrunk.width, kWidgetLayoutMinSize, 1e-6f, "å®½åº¦ç¼©å°ä¸éä»¥ä¸æ¶è¢«æ¬å°ä¸é");
            Check(shrunk.height >= kWidgetLayoutMinSize, "é«åº¦åæ ·ä¸ä½äºä¸é");
        }

        // å¾è¿:åè¿å»åååæ¥å¿é¡»åå°åå¤ ââ å®¿ä¸»ä¸è¯¥å ä¸ºæ¢äºä¸æ¬¡å±å°±è®©ç»ä»¶æªä½ã
        {
            WidgetLayout origin;
            origin.x = 0.35f;
            origin.y = 0.25f;
            origin.width = 0.25f;
            origin.height = 0.20f;
            const float from = 3440.0f / 1440.0f;
            const float to = 2560.0f / 1440.0f;
            const auto forward = MigrateWidgetLayout(origin, from, to);
            const auto back = MigrateWidgetLayout(forward, to, from);
            CheckNear(back.x, origin.x, 1e-5f, "å¾è¿è¿ç§»åå°å x(åè¿å»åååæ¥ä¸æª)");
            CheckNear(back.y, origin.y, 1e-5f, "å¾è¿è¿ç§»åå°å y");
            CheckNear(back.width, origin.width, 1e-5f, "å¾è¿è¿ç§»åå°åå®½åº¦(æ¯ä¾äºé)");
            CheckNear(back.height, origin.height, 1e-6f, "å¾è¿è¿ç§»ä¸æ¹åé«åº¦å æ¯");
        }

        // æ¾å¤§å°æ¾ä¸è¿æ¶**ç­æ¯**ç¼©å°:å®½åº¦é¡¶å° 1.0,ä½å½¢ç¶ä»ç¶ä¿ä½ã
        {
            WidgetLayout wide;
            wide.x = 0.10f;
            wide.y = 0.10f;
            wide.width = 0.80f;
            wide.height = 0.30f;
            const auto out = MigrateWidgetLayout(wide, 1.7778f, 0.5625f);  // æ¯ä¾ 3.16
            Check(out.width <= 1.0f + 1e-6f, "å®½åº¦å æ¯æ¾å¤§å°æ¾ä¸è¿æ¶è¢«ç­æ¯ç¼©å°");
            CheckNear((out.width / out.height) / (wide.width / wide.height), 1.7778f / 0.5625f, 1e-5f,
                      "ç­æ¯ç¼©å°ç¨åä¸ä¸ªç³»æ°,å½¢ç¶ä»ç¶ä¿ä½");
        }
    }

    // ---- 13. Layout policy: snapping, resize grip, bounded corner resize ----
    {
        // Edge margin snap
        const std::vector<WidgetNormRect> noSiblings;
        const auto edgeSnap = SnapWidgetPosition(0.012f, 0.010f, 0.20f, 0.20f, 1920.0f, 1080.0f, noSiblings);
        Check(edgeSnap.snappedX && edgeSnap.snappedY, "edge snap flags set");
        CheckNear(edgeSnap.x, 16.0f / 1920.0f, 1e-5f, "snap left edge to 16px margin");
        CheckNear(edgeSnap.y, 16.0f / 1080.0f, 1e-5f, "snap top edge to 16px margin");

        // Monitor horizontal center snap
        const auto centerSnap = SnapWidgetPosition(0.402f, 0.200f, 0.20f, 0.20f, 1920.0f, 1080.0f, noSiblings);
        CheckNear(centerSnap.x, 0.40f, 1e-5f, "snap X to monitor horizontal center");

        // Sibling gap snap (12px gap to the right of sibling ending at x=0.30)
        const std::vector<WidgetNormRect> siblings{{0.10f, 0.20f, 0.20f, 0.20f}};
        const float nearSiblingX = 0.30f + 10.0f / 1920.0f;
        const auto sibSnap = SnapWidgetPosition(nearSiblingX, 0.201f, 0.20f, 0.20f, 1920.0f, 1080.0f, siblings);
        CheckNear(sibSnap.x, 0.30f + 12.0f / 1920.0f, 1e-5f, "snap X to sibling right edge + gap");
        CheckNear(sibSnap.y, 0.20f, 1e-5f, "snap Y aligned with sibling top");

        // Grid fallback (16px step)
        const auto gridSnap = SnapWidgetPosition(0.15f, 0.25f, 0.20f, 0.20f, 1920.0f, 1080.0f, noSiblings);
        CheckNear(gridSnap.x * 1920.0f, std::round(0.15f * 1920.0f / 16.0f) * 16.0f, 1e-3f,
                  "grid snap rounds X to 16px step");
        CheckNear(gridSnap.y * 1080.0f, std::round(0.25f * 1080.0f / 16.0f) * 16.0f, 1e-3f,
                  "grid snap rounds Y to 16px step");

        // NaN / zero monitor safety
        const auto nanSnap = SnapWidgetPosition(
            std::numeric_limits<float>::quiet_NaN(), 2.0f, 0.20f, 0.20f, 0.0f, 0.0f, noSiblings);
        Check(std::isfinite(nanSnap.x) && std::isfinite(nanSnap.y) &&
                  nanSnap.x == 0.0f && nanSnap.y <= 0.80f + 1e-5f,
              "SnapWidgetPosition clamps NaN/out-of-bounds safely on invalid monitor");

        // HitTestResizeGrip
        Check(HitTestResizeGrip(190.0f, 195.0f, 200.0f, 200.0f), "bottom-right corner hits resize grip");
        Check(!HitTestResizeGrip(100.0f, 100.0f, 200.0f, 200.0f), "interior misses resize grip");
        Check(!HitTestResizeGrip(10.0f, 10.0f, 20.0f, 20.0f), "tiny widget disables resize grip");

        // Fixed widget refuses resize
        ContentGeometryPolicy fixedPolicy;
        fixedPolicy.defaultWidth = 0.25f;
        fixedPolicy.defaultHeight = 0.20f;
        fixedPolicy.minWidth = 0.25f;
        fixedPolicy.maxWidth = 0.25f;
        fixedPolicy.minHeight = 0.20f;
        fixedPolicy.maxHeight = 0.20f;
        fixedPolicy.resizeAllowed = false;
        const auto fixedOut = ComputeResizedWidgetRect(fixedPolicy, 0.1f, 0.1f, 0.25f, 0.20f, 0.1f, 0.1f);
        CheckNear(fixedOut.width, 0.25f, 1e-6f, "fixed policy ignores resize deltaW");
        CheckNear(fixedOut.height, 0.20f, 1e-6f, "fixed policy ignores resize deltaH");

        // Free resizable widget clamps to min/max and monitor right/bottom edge
        ContentGeometryPolicy freePolicy;
        freePolicy.defaultWidth = 0.25f;
        freePolicy.defaultHeight = 0.20f;
        freePolicy.minWidth = 0.15f;
        freePolicy.maxWidth = 0.45f;
        freePolicy.minHeight = 0.12f;
        freePolicy.maxHeight = 0.40f;
        freePolicy.resizeAllowed = true;
        const auto clampedBig = ComputeResizedWidgetRect(freePolicy, 0.70f, 0.75f, 0.25f, 0.20f, 0.50f, 0.50f);
        Check(clampedBig.x + clampedBig.width <= 1.0f + 1e-6f, "resize width clamped to monitor right");
        Check(clampedBig.y + clampedBig.height <= 1.0f + 1e-6f, "resize height clamped to monitor bottom");
        const auto clampedSmall = ComputeResizedWidgetRect(freePolicy, 0.10f, 0.10f, 0.25f, 0.20f, -0.50f, -0.50f);
        CheckNear(clampedSmall.width, 0.15f, 1e-6f, "resize width clamped to minWidth");
        CheckNear(clampedSmall.height, 0.12f, 1e-6f, "resize height clamped to minHeight");

        // Aspect-ratio-locked resize preserves aspectRatio AND validates through WhaleContentModel
        ContentDefinition lockedDef;
        lockedDef.id = L"test.resizable-locked";
        lockedDef.name = L"Locked Resizable";
        lockedDef.version = L"1.0.0";
        lockedDef.kind = ContentKind::Widget;
        lockedDef.runtime = ContentRuntimeKind::Scene;
        lockedDef.entry = L"scene.json";
        lockedDef.geometry.defaultWidth = 0.30f;
        lockedDef.geometry.defaultHeight = 0.20f;
        lockedDef.geometry.minWidth = 0.15f;
        lockedDef.geometry.maxWidth = 0.48f;
        lockedDef.geometry.minHeight = 0.10f;
        lockedDef.geometry.maxHeight = 0.32f;
        lockedDef.geometry.resizeAllowed = true;
        lockedDef.geometry.aspectRatio = 1.5f;
        const auto arOut = ComputeResizedWidgetRect(lockedDef.geometry, 0.10f, 0.10f, 0.30f, 0.20f, 0.09f, 0.01f);
        CheckNear(arOut.width / arOut.height, 1.5f, 1e-4f, "aspect-locked resize preserves ratio");
        ContentInstance arInst = At(arOut.x, arOut.y, arOut.width, arOut.height);
        arInst.instanceId = L"resize-1";
        arInst.definitionId = lockedDef.id;
        std::wstring arErr;
        Check(WhaleContentModel::ValidateInstance(lockedDef, arInst, &arErr),
              "aspect-locked resized instance passes WhaleContentModel::ValidateInstance");
    }

    if (g_failures != 0) {
        std::printf("\nå¤±è´¥ %d / %d\n", g_failures, g_checks);
        return 1;
    }
    std::printf("\nç»ä»¶å ä½:%zu ååèå±å¹,å¨é¨ %d é¡¹æ£æ¥éè¿\n", kReferenceMonitorCount, g_checks);
    return 0;
}
