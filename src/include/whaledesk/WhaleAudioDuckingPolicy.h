#pragma once

// WE-C3: Pure-logic policy for automatically muting or pausing wallpaper audio
// when another application is playing audio, with hysteresis and smooth fade-in.
// Zero Windows headers so it runs in both Linux pure-logic and MSVC test suites.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace whaledesk::wallpaper {

enum class OtherAppAudioAction {
    KeepPlaying = 0,
    Mute = 1,
    Pause = 2,
    Duck = 3,
};

inline OtherAppAudioAction ParseOtherAppAudioAction(std::wstring_view value) noexcept {
    if (value == L"keep" || value == L"KEEP") return OtherAppAudioAction::KeepPlaying;
    if (value == L"pause" || value == L"PAUSE") return OtherAppAudioAction::Pause;
    if (value == L"duck" || value == L"DUCK") return OtherAppAudioAction::Duck;
    return OtherAppAudioAction::Mute;
}

inline constexpr const wchar_t* OtherAppAudioActionKey(OtherAppAudioAction action) noexcept {
    switch (action) {
    case OtherAppAudioAction::KeepPlaying: return L"keep";
    case OtherAppAudioAction::Pause: return L"pause";
    case OtherAppAudioAction::Duck: return L"duck";
    case OtherAppAudioAction::Mute: break;
    }
    return L"mute";
}

struct AudioSessionProbeSample {
    std::uint32_t processId{};
    bool active{};
    bool systemSounds{};
    // Peak meter in [0, 1], or negative when meter is unavailable (falls back to `active`).
    float peakLevel{-1.0f};
};

inline bool HasOtherActiveAudioSession(
    std::span<const AudioSessionProbeSample> sessions,
    std::span<const std::uint32_t> excludedProcessIds,
    float peakThreshold = 0.002f) noexcept {
    for (const auto& s : sessions) {
        if (!s.active || s.systemSounds) continue;
        if (s.processId == 0) continue;
        bool excluded = false;
        for (const std::uint32_t pid : excludedProcessIds) {
            if (pid != 0 && s.processId == pid) {
                excluded = true;
                break;
            }
        }
        if (excluded) continue;
        if (s.peakLevel >= 0.0f && s.peakLevel < peakThreshold) continue;
        return true;
    }
    return false;
}

inline bool HasOtherActiveAudioSession(
    std::span<const AudioSessionProbeSample> sessions,
    std::uint32_t selfProcessId,
    float peakThreshold = 0.002f) noexcept {
    const std::uint32_t selfArr[1] = {selfProcessId};
    return HasOtherActiveAudioSession(sessions, selfArr, peakThreshold);
}

class WallpaperAudioDuckingState {
public:
    static constexpr double kDefaultReleaseDelayMs = 800.0;
    static constexpr double kDefaultFadeInMs = 350.0;
    static constexpr float kDefaultDuckVolumeFactor = 0.20f;

    void Update(bool otherAppPlaying, double nowMs) noexcept {
        if (!std::isfinite(nowMs)) return;
        if (otherAppPlaying) {
            ducked_ = true;
            lastActiveMs_ = nowMs;
            hasActiveStamp_ = true;
            unmutedAtMs_ = 0.0;
            return;
        }
        if (ducked_ && hasActiveStamp_ && (nowMs - lastActiveMs_) >= kDefaultReleaseDelayMs) {
            ducked_ = false;
            unmutedAtMs_ = nowMs;
        }
    }

    void Reset() noexcept {
        ducked_ = false;
        hasActiveStamp_ = false;
        lastActiveMs_ = 0.0;
        unmutedAtMs_ = 0.0;
    }

    bool Ducked() const noexcept { return ducked_; }

    bool EffectiveMuted(bool userMuted, OtherAppAudioAction action) const noexcept {
        if (userMuted) return true;
        return ducked_ && action == OtherAppAudioAction::Mute;
    }

    bool ShouldPause(OtherAppAudioAction action) const noexcept {
        return ducked_ && action == OtherAppAudioAction::Pause;
    }

    float EffectiveVolume(float userVolume, OtherAppAudioAction action, double nowMs) const noexcept {
        const float clamped = std::clamp(std::isfinite(userVolume) ? userVolume : 0.0f, 0.0f, 1.0f);
        if (action == OtherAppAudioAction::KeepPlaying) return clamped;
        const float duckFactor = (action == OtherAppAudioAction::Duck) ? kDefaultDuckVolumeFactor : 0.0f;
        const float duckedLevel = clamped * duckFactor;
        if (ducked_) return duckedLevel;
        if (unmutedAtMs_ > 0.0 && std::isfinite(nowMs)) {
            const double elapsed = nowMs - unmutedAtMs_;
            if (elapsed >= 0.0 && elapsed < kDefaultFadeInMs) {
                const double t = elapsed / kDefaultFadeInMs;
                return static_cast<float>(duckedLevel + (clamped - duckedLevel) * t);
            }
        }
        return clamped;
    }

private:
    bool ducked_{false};
    bool hasActiveStamp_{false};
    double lastActiveMs_{0.0};
    double unmutedAtMs_{0.0};
};

} // namespace whaledesk::wallpaper
