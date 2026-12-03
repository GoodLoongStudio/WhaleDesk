#include "whaledesk/AnimatedImageSequence.h"

#include <ole2.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace whaledesk::wallpaper {
namespace {

unsigned ClampDelay(unsigned delayMs) noexcept {
    if (delayMs == 0) return 100;
    return std::min(delayMs, 10000u);
}

bool ReadFileBytes(const std::wstring& path, std::vector<std::uint8_t>* bytes) {
    std::ifstream input(path, std::ios::binary);
    if (!input) return false;
    input.seekg(0, std::ios::end);
    const auto length = input.tellg();
    if (length <= 0 || length > 64 * 1024 * 1024) return false;
    input.seekg(0, std::ios::beg);
    bytes->resize(static_cast<std::size_t>(length));
    input.read(reinterpret_cast<char*>(bytes->data()), length);
    return static_cast<bool>(input);
}

std::uint32_t Read24(const std::uint8_t* data) noexcept {
    return static_cast<std::uint32_t>(data[0]) |
           (static_cast<std::uint32_t>(data[1]) << 8) |
           (static_cast<std::uint32_t>(data[2]) << 16);
}

void BlendPremultiplied(std::uint8_t* dst, const std::uint8_t* src) noexcept {
    const unsigned sa = src[3];
    if (sa == 0) return;
    if (sa == 255) {
        std::memcpy(dst, src, 4);
        return;
    }
    const unsigned inv = 255 - sa;
    for (int channel = 0; channel < 4; ++channel)
        dst[channel] = static_cast<std::uint8_t>(src[channel] + (dst[channel] * inv) / 255);
}

bool DecodeWicFrame(IWICImagingFactory* factory, IStream* stream,
                    std::vector<std::uint8_t>* bgra, unsigned* width, unsigned* height) {
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnLoad,
                                                decoder.GetAddressOf())))
        return false;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, frame.GetAddressOf()))) return false;
    UINT w = 0;
    UINT h = 0;
    if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0 || w > 8192 || h > 8192) return false;
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateFormatConverter(converter.GetAddressOf()))) return false;
    if (FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                     nullptr, 0.0, WICBitmapPaletteTypeMedianCut)))
        return false;
    bgra->assign(static_cast<std::size_t>(w) * h * 4u, 0);
    if (FAILED(converter->CopyPixels(nullptr, w * 4u, static_cast<UINT>(bgra->size()), bgra->data())))
        return false;
    *width = w;
    *height = h;
    return true;
}

bool LoadGif(IWICImagingFactory* factory, const std::wstring& path, AnimatedImageSequence* sequence) {
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                  WICDecodeMetadataCacheOnLoad, decoder.GetAddressOf())))
        return false;
    UINT count = 0;
    if (FAILED(decoder->GetFrameCount(&count)) || count < 2 || count > 480) return false;

    ComPtr<IWICBitmapFrameDecode> first;
    if (FAILED(decoder->GetFrame(0, first.GetAddressOf()))) return false;
    UINT canvasW = 0;
    UINT canvasH = 0;
    if (FAILED(first->GetSize(&canvasW, &canvasH)) || canvasW == 0 || canvasH == 0) return false;
    if (canvasW > 4096 || canvasH > 4096) return false;

    std::vector<std::uint8_t> canvas(static_cast<std::size_t>(canvasW) * canvasH * 4u, 0);
    std::vector<std::uint8_t> previous = canvas;
    sequence->frames.clear();
    sequence->frames.reserve(count);
    sequence->width = canvasW;
    sequence->height = canvasH;
    sequence->totalMs = 0;

    for (UINT index = 0; index < count; ++index) {
        ComPtr<IWICBitmapFrameDecode> frame;
        if (FAILED(decoder->GetFrame(index, frame.GetAddressOf()))) return false;
        UINT frameW = 0;
        UINT frameH = 0;
        if (FAILED(frame->GetSize(&frameW, &frameH))) return false;
        ComPtr<IWICFormatConverter> converter;
        if (FAILED(factory->CreateFormatConverter(converter.GetAddressOf()))) return false;
        if (FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                         nullptr, 0.0, WICBitmapPaletteTypeMedianCut)))
            return false;
        std::vector<std::uint8_t> pixels(static_cast<std::size_t>(frameW) * frameH * 4u, 0);
        if (FAILED(converter->CopyPixels(nullptr, frameW * 4u, static_cast<UINT>(pixels.size()), pixels.data())))
            return false;

        UINT left = 0;
        UINT top = 0;
        unsigned delay = 100;
        unsigned disposal = 1;
        ComPtr<IWICMetadataQueryReader> meta;
        if (SUCCEEDED(frame->GetMetadataQueryReader(meta.GetAddressOf()))) {
            PROPVARIANT value;
            PropVariantInit(&value);
            if (SUCCEEDED(meta->GetMetadataByName(L"/imgdesc/Left", &value)) && value.vt == VT_UI2)
                left = value.uiVal;
            PropVariantClear(&value);
            PropVariantInit(&value);
            if (SUCCEEDED(meta->GetMetadataByName(L"/imgdesc/Top", &value)) && value.vt == VT_UI2)
                top = value.uiVal;
            PropVariantClear(&value);
            PropVariantInit(&value);
            if (SUCCEEDED(meta->GetMetadataByName(L"/grct/Delay", &value)) && value.vt == VT_UI2)
                delay = ClampDelay(static_cast<unsigned>(value.uiVal) * 10u);
            PropVariantClear(&value);
            PropVariantInit(&value);
            if (SUCCEEDED(meta->GetMetadataByName(L"/grct/Disposal", &value)) &&
                (value.vt == VT_UI1 || value.vt == VT_UI2))
                disposal = value.vt == VT_UI1 ? value.bVal : value.uiVal;
            PropVariantClear(&value);
        }

        previous = canvas;
        for (UINT y = 0; y < frameH; ++y) {
            const UINT canvasY = top + y;
            if (canvasY >= canvasH) break;
            for (UINT x = 0; x < frameW; ++x) {
                const UINT canvasX = left + x;
                if (canvasX >= canvasW) break;
                auto* dst = canvas.data() + (static_cast<std::size_t>(canvasY) * canvasW + canvasX) * 4u;
                const auto* src = pixels.data() + (static_cast<std::size_t>(y) * frameW + x) * 4u;
                if (src[3] == 0) continue;
                BlendPremultiplied(dst, src);
            }
        }

        AnimatedImageFrame stored;
        stored.width = canvasW;
        stored.height = canvasH;
        stored.delayMs = delay;
        stored.bgra = canvas;
        sequence->totalMs += delay;
        sequence->frames.push_back(std::move(stored));

        if (disposal == 2) {
            std::fill(canvas.begin(), canvas.end(), 0);
        } else if (disposal == 3) {
            canvas = previous;
        }
    }
    return sequence->frames.size() >= 2 && sequence->totalMs > 0;
}

bool WrapWebpFrame(const std::uint8_t* bitstream, std::size_t size, std::vector<std::uint8_t>* file) {
    if (size < 4) return false;
    const bool vp8 = std::memcmp(bitstream, "VP8 ", 4) == 0;
    const bool vp8l = std::memcmp(bitstream, "VP8L", 4) == 0;
    if (!vp8 && !vp8l) return false;
    const std::uint32_t chunkSize = static_cast<std::uint32_t>(size - 8);
    const std::uint32_t riffSize = 4 + 8 + chunkSize;
    file->resize(8 + 4 + riffSize);
    std::memcpy(file->data(), "RIFF", 4);
    std::memcpy(file->data() + 4, &riffSize, 4);
    std::memcpy(file->data() + 8, "WEBP", 4);
    std::memcpy(file->data() + 12, bitstream, size);
    return true;
}

bool LoadWebp(IWICImagingFactory* factory, const std::wstring& path, AnimatedImageSequence* sequence) {
    std::vector<std::uint8_t> file;
    if (!ReadFileBytes(path, &file) || file.size() < 12) return false;
    if (std::memcmp(file.data(), "RIFF", 4) != 0 || std::memcmp(file.data() + 8, "WEBP", 4) != 0)
        return false;

    unsigned canvasW = 0;
    unsigned canvasH = 0;
    std::vector<std::pair<std::size_t, std::size_t>> frames;
    std::vector<unsigned> delays;
    for (std::size_t offset = 12; offset + 8 <= file.size();) {
        char tag[5] = {};
        std::memcpy(tag, file.data() + offset, 4);
        std::uint32_t chunk = 0;
        std::memcpy(&chunk, file.data() + offset + 4, 4);
        const std::size_t payload = offset + 8;
        if (payload + chunk > file.size()) break;
        if (std::memcmp(tag, "VP8X", 4) == 0 && chunk >= 10) {
            canvasW = Read24(file.data() + payload + 4) + 1;
            canvasH = Read24(file.data() + payload + 7) + 1;
        } else if (std::memcmp(tag, "ANMF", 4) == 0 && chunk >= 16) {
            frames.emplace_back(payload, chunk);
            delays.push_back(ClampDelay(Read24(file.data() + payload + 12)));
        }
        offset = payload + chunk + (chunk & 1u);
    }
    if (frames.size() < 2 || canvasW == 0 || canvasH == 0 || canvasW > 4096 || canvasH > 4096)
        return false;

    std::vector<std::uint8_t> canvas(static_cast<std::size_t>(canvasW) * canvasH * 4u, 0);
    sequence->frames.clear();
    sequence->width = canvasW;
    sequence->height = canvasH;
    sequence->totalMs = 0;
    for (std::size_t i = 0; i < frames.size(); ++i) {
        const auto* payload = file.data() + frames[i].first;
        const std::size_t chunk = frames[i].second;
        const unsigned x = Read24(payload) * 2u;
        const unsigned y = Read24(payload + 3) * 2u;
        std::vector<std::uint8_t> wrapped;
        if (!WrapWebpFrame(payload + 16, chunk - 16, &wrapped)) continue;
        ComPtr<IStream> stream;
        if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, stream.GetAddressOf()))) continue;
        ULONG written = 0;
        if (FAILED(stream->Write(wrapped.data(), static_cast<ULONG>(wrapped.size()), &written))) continue;
        LARGE_INTEGER zero{};
        stream->Seek(zero, STREAM_SEEK_SET, nullptr);
        std::vector<std::uint8_t> pixels;
        unsigned frameW = 0;
        unsigned frameH = 0;
        if (!DecodeWicFrame(factory, stream.Get(), &pixels, &frameW, &frameH)) continue;
        const unsigned disposal = payload[15] & 1u;
        std::vector<std::uint8_t> snapshot = canvas;
        for (unsigned row = 0; row < frameH; ++row) {
            if (y + row >= canvasH) break;
            for (unsigned col = 0; col < frameW; ++col) {
                if (x + col >= canvasW) break;
                auto* dst = canvas.data() + (static_cast<std::size_t>(y + row) * canvasW + (x + col)) * 4u;
                const auto* src = pixels.data() + (static_cast<std::size_t>(row) * frameW + col) * 4u;
                BlendPremultiplied(dst, src);
            }
        }
        AnimatedImageFrame stored;
        stored.width = canvasW;
        stored.height = canvasH;
        stored.delayMs = delays[i];
        stored.bgra = canvas;
        sequence->totalMs += stored.delayMs;
        sequence->frames.push_back(std::move(stored));
        if (disposal == 1) canvas = std::move(snapshot);
    }
    return sequence->frames.size() >= 2 && sequence->totalMs > 0;
}

} // namespace

bool LoadAnimatedImageSequence(const std::wstring& path, AnimatedImageSequence* sequence) {
    if (!sequence || path.empty()) return false;
    *sequence = {};
    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(factory.GetAddressOf()))))
        return false;
    const auto dot = path.find_last_of(L'.');
    std::wstring extension = dot == std::wstring::npos ? L"" : path.substr(dot);
    for (auto& ch : extension) ch = static_cast<wchar_t>(towlower(ch));
    if (extension == L".gif") return LoadGif(factory.Get(), path, sequence);
    if (extension == L".webp") return LoadWebp(factory.Get(), path, sequence);
    return false;
}

unsigned AnimatedFrameIndex(const AnimatedImageSequence& sequence, double seconds) noexcept {
    if (sequence.frames.empty() || sequence.totalMs == 0 || !std::isfinite(seconds)) return 0;
    double wrapped = std::fmod(seconds * 1000.0, static_cast<double>(sequence.totalMs));
    if (wrapped < 0.0) wrapped += sequence.totalMs;
    unsigned cursor = 0;
    for (std::size_t i = 0; i < sequence.frames.size(); ++i) {
        cursor += sequence.frames[i].delayMs;
        if (wrapped < cursor) return static_cast<unsigned>(i);
    }
    return 0;
}

} // namespace whaledesk::wallpaper
