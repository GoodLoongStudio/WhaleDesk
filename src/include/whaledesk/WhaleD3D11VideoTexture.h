#pragma once

// WE-C4: Media Foundation SourceReader -> D3D11 dynamic BGRA video texture pipeline.
// Dynamically resolves MFPlat.dll and MFReadWrite.dll entry points and defines the
// standard MF attribute/format GUIDs inline so every D3D11 target (including unit
// tests) links cleanly without extra import libraries.

#include "whaledesk/WhaleVideoAssetPolicy.h"

#include <windows.h>
#include <d3d11.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string>

namespace whaledesk::content {

class WhaleD3D11VideoTexture {
public:
    WhaleD3D11VideoTexture() = default;
    ~WhaleD3D11VideoTexture() { Reset(); }

    WhaleD3D11VideoTexture(const WhaleD3D11VideoTexture&) = delete;
    WhaleD3D11VideoTexture& operator=(const WhaleD3D11VideoTexture&) = delete;

    bool Initialize(
        ID3D11Device* device,
        const std::filesystem::path& filePath,
        std::wstring* error = nullptr) {
        Reset();
        if (!device) return Fail(error, L"Video texture D3D11 device is null.");
        if (filePath.empty()) return Fail(error, L"Video texture path is empty.");
        std::error_code ec;
        if (!std::filesystem::is_regular_file(filePath, ec))
            return Fail(error, L"Video asset file does not exist: " + filePath.wstring());

        if (!EnsureMfApi(error)) return false;

        const HRESULT mfHr = mfStartup_(MF_VERSION, MFSTARTUP_LITE);
        if (FAILED(mfHr)) return Fail(error, L"MFStartup failed for D3D11 video texture.");
        mfStarted_ = true;

        Microsoft::WRL::ComPtr<IMFAttributes> attrs;
        if (FAILED(mfCreateAttributes_(attrs.GetAddressOf(), 2)) || !attrs) {
            Reset();
            return Fail(error, L"Cannot create Media Foundation SourceReader attributes.");
        }
        attrs->SetUINT32(kMfSourceReaderEnableVideoProcessing, TRUE);

        Microsoft::WRL::ComPtr<IMFSourceReader> reader;
        const std::wstring url = filePath.wstring();
        if (FAILED(mfCreateSourceReaderFromUrl_(url.c_str(), attrs.Get(), reader.GetAddressOf())) || !reader) {
            Reset();
            return Fail(error, L"Media Foundation cannot open video asset: " + url);
        }

        // Disable non-video streams so audio packets never stall video decoding.
        reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
        reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), TRUE);

        Microsoft::WRL::ComPtr<IMFMediaType> outputType;
        if (FAILED(mfCreateMediaType_(outputType.GetAddressOf())) || !outputType) {
            Reset();
            return Fail(error, L"Cannot allocate Media Foundation RGB32 media type.");
        }
        outputType->SetGUID(kMfMtMajorType, kMfMediaTypeVideo);
        outputType->SetGUID(kMfMtSubtype, kMfVideoFormatRgb32);
        if (FAILED(reader->SetCurrentMediaType(
                static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, outputType.Get()))) {
            Reset();
            return Fail(error, L"Cannot configure RGB32 video output on SourceReader: " + url);
        }

        Microsoft::WRL::ComPtr<IMFMediaType> currentType;
        if (FAILED(reader->GetCurrentMediaType(
                static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), currentType.GetAddressOf())) || !currentType) {
            Reset();
            return Fail(error, L"Cannot query configured video media type.");
        }

        UINT64 packedSize = 0;
        if (FAILED(currentType->GetUINT64(kMfMtFrameSize, &packedSize))) {
            Reset();
            return Fail(error, L"Video stream does not report frame dimensions.");
        }
        const UINT32 width = static_cast<UINT32>(packedSize >> 32);
        const UINT32 height = static_cast<UINT32>(packedSize & 0xFFFFFFFFu);
        if (width == 0 || height == 0 || width > 8192 || height > 8192) {
            Reset();
            return Fail(error, L"Video frame dimensions are outside D3D11 v1 limits.");
        }

        UINT32 strideRaw = 0;
        if (SUCCEEDED(currentType->GetUINT32(kMfMtDefaultStride, &strideRaw))) {
            defaultStride_ = static_cast<std::int32_t>(strideRaw);
        } else {
            defaultStride_ = static_cast<std::int32_t>(width * 4u);
        }

        PROPVARIANT durProp{};
        PropVariantInit(&durProp);
        if (SUCCEEDED(reader->GetPresentationAttribute(
                static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE), kMfPdDuration, &durProp))) {
            if (durProp.vt == VT_UI8) durationSeconds_ = static_cast<double>(durProp.uhVal.QuadPart) / 1e7;
            else if (durProp.vt == VT_I8) durationSeconds_ = static_cast<double>(durProp.hVal.QuadPart) / 1e7;
        }
        PropVariantClear(&durProp);

        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DYNAMIC;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, texture_.GetAddressOf()))) {
            Reset();
            return Fail(error, L"Cannot create D3D11 dynamic video texture.");
        }
        if (FAILED(device->CreateShaderResourceView(texture_.Get(), nullptr, srv_.GetAddressOf()))) {
            Reset();
            return Fail(error, L"Cannot create D3D11 video texture SRV.");
        }

        reader_ = std::move(reader);
        width_ = width;
        height_ = height;
        hasFrame_ = false;
        lastSampleSeconds_ = -1.0;
        if (error) error->clear();
        return true;
    }

    bool Update(
        ID3D11DeviceContext* context,
        double sceneSeconds,
        bool loop,
        double playbackRate,
        std::wstring* error = nullptr) {
        if (!context || !reader_ || !texture_) return Fail(error, L"D3D11 video texture is not initialized.");

        const double targetSec = ComputeVideoLoopTimestamp(sceneSeconds, durationSeconds_, playbackRate, loop);
        if (hasFrame_ && targetSec < lastSampleSeconds_ - 0.15) {
            SeekZero();
        }
        if (hasFrame_ && targetSec <= lastSampleSeconds_ + 0.008) {
            if (error) error->clear();
            return true;
        }

        Microsoft::WRL::ComPtr<IMFSample> latestSample;
        LONGLONG latestTimestamp = 0;
        constexpr int kMaxStepsPerFrame = 8;
        for (int step = 0; step < kMaxStepsPerFrame; ++step) {
            DWORD streamIndex = 0;
            DWORD flags = 0;
            LONGLONG timestamp = 0;
            Microsoft::WRL::ComPtr<IMFSample> sample;
            const HRESULT hr = reader_->ReadSample(
                static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM),
                0,
                &streamIndex,
                &flags,
                &timestamp,
                sample.GetAddressOf());
            if (FAILED(hr)) return Fail(error, L"Video SourceReader::ReadSample failed.");

            if ((flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0) {
                if (!loop) break;
                SeekZero();
                continue;
            }
            if (!sample) continue;
            latestSample = std::move(sample);
            latestTimestamp = timestamp;
            const double sampleSec = static_cast<double>(timestamp) / 1e7;
            if (sampleSec >= targetSec || !hasFrame_) break;
        }

        if (latestSample) {
            if (!UploadSample(context, latestSample.Get(), error)) return false;
            lastSampleSeconds_ = static_cast<double>(latestTimestamp) / 1e7;
            hasFrame_ = true;
        }
        if (error) error->clear();
        return true;
    }

    void Reset() noexcept {
        srv_.Reset();
        texture_.Reset();
        reader_.Reset();
        if (mfStarted_ && mfShutdown_) mfShutdown_();
        mfStarted_ = false;
        width_ = 0;
        height_ = 0;
        defaultStride_ = 0;
        durationSeconds_ = 0.0;
        lastSampleSeconds_ = -1.0;
        hasFrame_ = false;
    }

    ID3D11ShaderResourceView* ShaderResourceView() const noexcept { return srv_.Get(); }
    UINT32 Width() const noexcept { return width_; }
    UINT32 Height() const noexcept { return height_; }
    bool Valid() const noexcept { return reader_ && texture_ && srv_; }

private:
    using MfStartupFn = HRESULT (STDAPICALLTYPE*)(ULONG, DWORD);
    using MfShutdownFn = HRESULT (STDAPICALLTYPE*)();
    using MfCreateAttributesFn = HRESULT (STDAPICALLTYPE*)(IMFAttributes**, UINT32);
    using MfCreateMediaTypeFn = HRESULT (STDAPICALLTYPE*)(IMFMediaType**);
    using MfCreateSourceReaderFromUrlFn = HRESULT (STDAPICALLTYPE*)(LPCWSTR, IMFAttributes*, IMFSourceReader**);

    static constexpr GUID kMfSourceReaderEnableVideoProcessing = {
        0xfb394f3d, 0xccf1, 0x42ee, {0xbb, 0xb3, 0xf9, 0xb8, 0x45, 0xd5, 0x68, 0x1d}};
    static constexpr GUID kMfMtMajorType = {
        0x48eba18e, 0xf8c9, 0x4687, {0xbf, 0x11, 0x0a, 0x74, 0xc9, 0xf9, 0x6a, 0x8f}};
    static constexpr GUID kMfMtSubtype = {
        0xf7e34c9a, 0x42e8, 0x4714, {0xb7, 0x4b, 0xcb, 0x29, 0xd7, 0x2c, 0x35, 0xe5}};
    static constexpr GUID kMfMtFrameSize = {
        0x1652c33d, 0xd6b2, 0x4012, {0xb8, 0x34, 0x72, 0x03, 0x08, 0x49, 0xa3, 0x7d}};
    static constexpr GUID kMfMtDefaultStride = {
        0x644b4e48, 0x1e02, 0x4516, {0xb0, 0xeb, 0xc0, 0x1c, 0xa9, 0xd4, 0x9a, 0xc6}};
    static constexpr GUID kMfMediaTypeVideo = {
        0x73646976, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
    static constexpr GUID kMfVideoFormatRgb32 = {
        0x00000016, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
    static constexpr GUID kMfPdDuration = {
        0x6c990d33, 0xbb8e, 0x477a, {0x85, 0x98, 0x0d, 0x5d, 0x96, 0xfc, 0xd8, 0x8a}};

    static bool Fail(std::wstring* error, std::wstring message) {
        if (error) *error = std::move(message);
        return false;
    }

    bool EnsureMfApi(std::wstring* error) {
        if (mfStartup_ && mfShutdown_ && mfCreateAttributes_ && mfCreateMediaType_ && mfCreateSourceReaderFromUrl_)
            return true;
        HMODULE mfplat = LoadLibraryW(L"mfplat.dll");
        HMODULE mfreadwrite = LoadLibraryW(L"mfreadwrite.dll");
        if (!mfplat || !mfreadwrite)
            return Fail(error, L"Windows Media Foundation (mfplat.dll / mfreadwrite.dll) is unavailable.");
        mfStartup_ = reinterpret_cast<MfStartupFn>(GetProcAddress(mfplat, "MFStartup"));
        mfShutdown_ = reinterpret_cast<MfShutdownFn>(GetProcAddress(mfplat, "MFShutdown"));
        mfCreateAttributes_ = reinterpret_cast<MfCreateAttributesFn>(GetProcAddress(mfplat, "MFCreateAttributes"));
        mfCreateMediaType_ = reinterpret_cast<MfCreateMediaTypeFn>(GetProcAddress(mfplat, "MFCreateMediaType"));
        mfCreateSourceReaderFromUrl_ =
            reinterpret_cast<MfCreateSourceReaderFromUrlFn>(GetProcAddress(mfreadwrite, "MFCreateSourceReaderFromURL"));
        if (!mfStartup_ || !mfShutdown_ || !mfCreateAttributes_ || !mfCreateMediaType_ || !mfCreateSourceReaderFromUrl_)
            return Fail(error, L"Media Foundation SourceReader exports are incomplete.");
        return true;
    }

    void SeekZero() noexcept {
        if (!reader_) return;
        PROPVARIANT pos{};
        PropVariantInit(&pos);
        pos.vt = VT_I8;
        pos.hVal.QuadPart = 0;
        reader_->SetCurrentPosition(GUID_NULL, pos);
        PropVariantClear(&pos);
        lastSampleSeconds_ = -1.0;
    }

    bool UploadSample(ID3D11DeviceContext* context, IMFSample* sample, std::wstring* error) {
        Microsoft::WRL::ComPtr<IMFMediaBuffer> buffer;
        if (FAILED(sample->ConvertToContiguousBuffer(buffer.GetAddressOf())) || !buffer)
            return Fail(error, L"Cannot convert video sample to contiguous buffer.");

        BYTE* srcBytes = nullptr;
        DWORD maxLen = 0;
        DWORD curLen = 0;
        if (FAILED(buffer->Lock(&srcBytes, &maxLen, &curLen)) || !srcBytes)
            return Fail(error, L"Cannot lock video frame buffer.");

        D3D11_MAPPED_SUBRESOURCE mapped{};
        const HRESULT mapHr = context->Map(texture_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
        if (FAILED(mapHr)) {
            buffer->Unlock();
            return Fail(error, L"Cannot map D3D11 dynamic video texture.");
        }

        const std::size_t rowBytes = static_cast<std::size_t>(width_) * 4u;
        const std::int32_t absStride = defaultStride_ < 0 ? -defaultStride_ : defaultStride_;
        const std::size_t srcStride = absStride >= static_cast<std::int32_t>(rowBytes)
            ? static_cast<std::size_t>(absStride) : rowBytes;
        const bool bottomUp = defaultStride_ < 0;
        auto* dstRows = static_cast<std::uint8_t*>(mapped.pData);

        if (srcStride * static_cast<std::size_t>(height_) <= static_cast<std::size_t>(curLen)) {
            for (UINT32 y = 0; y < height_; ++y) {
                const UINT32 srcY = bottomUp ? (height_ - 1u - y) : y;
                const std::uint8_t* srcRow = srcBytes + static_cast<std::size_t>(srcY) * srcStride;
                std::uint8_t* dstRow = dstRows + static_cast<std::size_t>(y) * mapped.RowPitch;
                std::memcpy(dstRow, srcRow, rowBytes);
                // MFVideoFormat_RGB32 leaves the top byte undefined (X8R8G8B8); force opaque alpha.
                for (UINT32 x = 0; x < width_; ++x) dstRow[static_cast<std::size_t>(x) * 4u + 3u] = 0xFFu;
            }
        }

        context->Unmap(texture_.Get(), 0);
        buffer->Unlock();
        return true;
    }

    MfStartupFn mfStartup_{};
    MfShutdownFn mfShutdown_{};
    MfCreateAttributesFn mfCreateAttributes_{};
    MfCreateMediaTypeFn mfCreateMediaType_{};
    MfCreateSourceReaderFromUrlFn mfCreateSourceReaderFromUrl_{};
    bool mfStarted_{};
    Microsoft::WRL::ComPtr<IMFSourceReader> reader_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv_;
    UINT32 width_{};
    UINT32 height_{};
    std::int32_t defaultStride_{};
    double durationSeconds_{};
    double lastSampleSeconds_{-1.0};
    bool hasFrame_{};
};

} // namespace whaledesk::content
