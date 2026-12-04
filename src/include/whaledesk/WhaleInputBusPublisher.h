#pragma once

#include "whaledesk/WhaleInputBus.h"
#include "whaledesk/WhaleSceneRuntime.h"

#include <iomanip>
#include <locale>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace whaledesk::content {

// Writes analysed audio and pointer state into a scene's InputBus.
//
// The scene declares the channels it consumes; the publisher only ever writes those.
// That single rule is what keeps a channel contract honest: a producer cannot
// introduce a value the scene never asked for, and a scene cannot record a channel
// the product does not define.
//
// Returns the channels it wrote so a host can decide whether another frame is
// needed without diffing the whole property store.
class InputBusPublisher {
public:
    struct Written {
        std::vector<std::wstring> ids;
        bool any{};
    };

    explicit InputBusPublisher(WhaleSceneRuntime& runtime) : runtime_(runtime) {}

    // Audio spectrum from AudioSpectrumAnalyzer::Analyze. Writes the bands, the
    // spectrum bins and the overall level for whichever of those the scene declares.
    Written PublishAudio(const inputbus::AudioSpectrumFrame& frame) {
        Written written;
        WriteFloat(written, inputbus::kAudioLevel, frame.level);
        WriteFloat(written, inputbus::kAudioBass, frame.bands[0]);
        WriteFloat(written, inputbus::kAudioLowMid, frame.bands[1]);
        WriteFloat(written, inputbus::kAudioMid, frame.bands[2]);
        WriteFloat(written, inputbus::kAudioHighMid, frame.bands[3]);
        WriteFloat(written, inputbus::kAudioTreble, frame.bands[4]);
        PublishSpectrum(written, frame);
        // The beat channel is an edge: writing it true only on the onset frame is
        // what lets AnimationTriggerMode::InputRisingEdge work. Writing a level here
        // instead would make every frame a rising edge after silence.
        if (frame.beat) {
            if (runtime_.SetInput(inputbus::kAudioBeat, true, &error_)) {
                written.ids.emplace_back(std::wstring(inputbus::kAudioBeat));
                written.any = true;
            }
        } else if (runtime_.GetInput(inputbus::kAudioBeat)) {
            // Clear the previous frame's true so the next onset is a real edge.
            if (runtime_.SetInput(inputbus::kAudioBeat, false, &error_)) {
                written.ids.emplace_back(std::wstring(inputbus::kAudioBeat));
                written.any = true;
            }
        }
        return written;
    }

    // Pointer state from PointerNormalizer::Apply. `interactive` says whether this
    // wallpaper has opted out of click-through; when it has not, the press/click
    // channels are withheld rather than synthesized as false.
    Written PublishPointer(const inputbus::PointerNormalizer::Result& pointer, bool interactive) {
        Written written;
        WriteFloat(written, inputbus::kPointerX, pointer.x);
        WriteFloat(written, inputbus::kPointerY, pointer.y);
        WriteBool(written, inputbus::kPointerInside, pointer.inside);
        if (interactive) {
            WriteBool(written, inputbus::kPointerDown, pointer.down);
            if (pointer.clicked) WriteBool(written, inputbus::kPointerClick, true);
            if (pointer.entered) WriteBool(written, inputbus::kPointerEnter, true);
            if (pointer.left) WriteBool(written, inputbus::kPointerLeave, true);
            // Non-firing edge channels are reset so the next transition is an edge.
            if (!pointer.clicked) WriteBool(written, inputbus::kPointerClick, false);
            if (!pointer.entered) WriteBool(written, inputbus::kPointerEnter, false);
            if (!pointer.left) WriteBool(written, inputbus::kPointerLeave, false);
        }
        return written;
    }

    const std::wstring& LastError() const noexcept { return error_; }

private:
    void WriteFloat(Written& written, std::wstring_view id, double value) {
        if (!runtime_.GetInput(id)) return;
        if (runtime_.SetInput(id, value, &error_)) {
            written.ids.emplace_back(std::wstring(id));
            written.any = true;
        }
    }

    void WriteBool(Written& written, std::wstring_view id, bool value) {
        if (!runtime_.GetInput(id)) return;
        if (runtime_.SetInput(id, value, &error_)) {
            written.ids.emplace_back(std::wstring(id));
            written.any = true;
        }
    }

    void PublishSpectrum(Written& written, const inputbus::AudioSpectrumFrame& frame) {
        if (const auto* declared = runtime_.GetInput(inputbus::kAudioSpectrum)) {
            bool wrote = false;
            if (std::holds_alternative<Vec4>(*declared)) {
                auto avg4 = [&](std::size_t start) {
                    return 0.25 * (frame.spectrum[start] + frame.spectrum[start + 1] +
                                   frame.spectrum[start + 2] + frame.spectrum[start + 3]);
                };
                wrote = runtime_.SetInput(
                    inputbus::kAudioSpectrum,
                    Vec4{avg4(0), avg4(4), avg4(8), avg4(12)},
                    &error_);
            } else if (std::holds_alternative<std::wstring>(*declared)) {
                std::wostringstream ss;
                ss.imbue(std::locale::classic());
                ss << std::fixed << std::setprecision(4);
                for (std::size_t i = 0; i < inputbus::kSpectrumBins; ++i) {
                    if (i != 0) ss << L',';
                    ss << frame.spectrum[i];
                }
                wrote = runtime_.SetInput(inputbus::kAudioSpectrum, ss.str(), &error_);
            } else if (std::holds_alternative<double>(*declared)) {
                double sum = 0.0;
                for (double v : frame.spectrum) sum += v;
                wrote = runtime_.SetInput(
                    inputbus::kAudioSpectrum,
                    sum / static_cast<double>(inputbus::kSpectrumBins),
                    &error_);
            }
            if (wrote) {
                written.ids.emplace_back(std::wstring(inputbus::kAudioSpectrum));
                written.any = true;
            }
        }

        for (std::size_t i = 0; i < inputbus::kSpectrumBins; ++i) {
            const std::wstring binId = inputbus::AudioSpectrumBinChannel(i);
            WriteFloat(written, binId, frame.spectrum[i]);
        }
    }

    WhaleSceneRuntime& runtime_;
    std::wstring error_;
};

} // namespace whaledesk::content
