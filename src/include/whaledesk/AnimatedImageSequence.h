#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace whaledesk::wallpaper {

struct AnimatedImageFrame {
    std::vector<std::uint8_t> bgra;
    unsigned width{};
    unsigned height{};
    unsigned delayMs{100};
};

struct AnimatedImageSequence {
    unsigned width{};
    unsigned height{};
    unsigned totalMs{};
    std::vector<AnimatedImageFrame> frames;
};

// Loads a multi-frame GIF or animated WebP. Returns false for a still image
// or a file this decoder cannot animate, so the caller keeps the static path.
bool LoadAnimatedImageSequence(const std::wstring& path, AnimatedImageSequence* sequence);

unsigned AnimatedFrameIndex(const AnimatedImageSequence& sequence, double seconds) noexcept;

} // namespace whaledesk::wallpaper
