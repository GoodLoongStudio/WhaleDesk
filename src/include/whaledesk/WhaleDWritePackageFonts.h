#pragma once

// WALL-01 / WE-A4: Private DirectWrite font collection loader for package-bundled
// `asset.font` files (.ttf / .otf / .ttc / .otc), shared by D2D and D3D11 backends.
// Uses DirectWrite 1.0 IDWriteFontCollectionLoader (<dwrite.h>) so it compiles
// cleanly under both MSVC and mingw-w64 without requiring dwrite_3.h.

#include "whaledesk/WhaleAssetDatabase.h"
#include "whaledesk/WhaleFontAssetPolicy.h"
#include "whaledesk/WhaleSceneModel.h"

#include <dwrite.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <new>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace whaledesk::content {

class WhalePackageFontBundle {
public:
    WhalePackageFontBundle() = default;
    ~WhalePackageFontBundle() { Reset(); }

    WhalePackageFontBundle(const WhalePackageFontBundle&) = delete;
    WhalePackageFontBundle& operator=(const WhalePackageFontBundle&) = delete;

    bool Build(
        IDWriteFactory* factory,
        const SceneDefinition& scene,
        const WhaleAssetDatabase& assets,
        std::wstring* error) {
        Reset();
        if (!factory) {
            if (error) *error = L"DirectWrite factory is null when loading package fonts.";
            return false;
        }

        std::vector<std::pair<std::wstring, std::filesystem::path>> fontAssets;
        for (const auto& asset : scene.assets) {
            if (asset.type != AssetType::Font) continue;
            const auto* record = assets.Find(asset.id);
            if (!record) {
                if (error) *error = L"Font asset is missing from package asset database: " + asset.id;
                return false;
            }
            if (!ValidateFontFileOnDisk(record->resolvedPath, asset.id, error)) return false;
            fontAssets.emplace_back(asset.id, record->resolvedPath);
        }
        if (fontAssets.empty()) {
            if (error) error->clear();
            return true;
        }

        auto* rawLoader = new (std::nothrow) CollectionLoader();
        if (!rawLoader) {
            if (error) *error = L"Out of memory creating DirectWrite font collection loader.";
            return false;
        }
        loader_.Attach(rawLoader);
        factory_ = factory;
        if (FAILED(factory_->RegisterFontCollectionLoader(loader_.Get()))) {
            loader_.Reset();
            factory_.Reset();
            if (error) *error = L"Cannot register DirectWrite private font collection loader.";
            return false;
        }
        loaderRegistered_ = true;

        std::vector<std::wstring> allPaths;
        allPaths.reserve(fontAssets.size());
        for (const auto& [assetId, path] : fontAssets) {
            const std::wstring pathStr = path.wstring();
            allPaths.push_back(pathStr);

            Microsoft::WRL::ComPtr<IDWriteFontCollection> singleCollection;
            if (!CreateCollectionForFiles({pathStr}, singleCollection.GetAddressOf(), error)) {
                Reset();
                return false;
            }
            std::wstring familyName;
            if (!ExtractPrimaryFamilyName(singleCollection.Get(), &familyName)) {
                Reset();
                if (error) *error = L"Font asset contains no readable font family: " + assetId;
                return false;
            }
            byAssetId_.emplace(assetId, AssetFontEntry{std::move(singleCollection), std::move(familyName)});
        }

        if (!CreateCollectionForFiles(allPaths, allFontsCollection_.GetAddressOf(), error)) {
            Reset();
            return false;
        }
        if (error) error->clear();
        return true;
    }

    // Resolves which IDWriteFontCollection and family name to pass to CreateTextFormat.
    //   1. If `fontAssetId` is non-empty, uses that asset's private collection (and uses
    //      the font's own family name if `requestedFamily` is empty or not in that asset).
    //   2. Otherwise, if `requestedFamily` matches a family in the package's bundled fonts,
    //      uses the package font collection automatically.
    //   3. Otherwise returns nullptr (system font collection) and normalized family name.
    bool ResolveForText(
        const std::wstring& fontAssetId,
        const std::wstring& requestedFamily,
        IDWriteFontCollection** outCollection,
        std::wstring* outFamily,
        std::wstring* error) const {
        if (outCollection) *outCollection = nullptr;
        if (outFamily) outFamily->clear();

        if (!fontAssetId.empty()) {
            const auto it = byAssetId_.find(fontAssetId);
            if (it == byAssetId_.end() || !it->second.collection) {
                if (error) *error = L"TextRenderer fontAsset is not loaded from the package: " + fontAssetId;
                return false;
            }
            if (outCollection) *outCollection = it->second.collection.Get();
            if (outFamily) {
                if (!requestedFamily.empty() && CollectionHasFamily(it->second.collection.Get(), requestedFamily)) {
                    *outFamily = requestedFamily;
                } else {
                    *outFamily = it->second.primaryFamilyName;
                }
            }
            if (error) error->clear();
            return true;
        }

        if (!requestedFamily.empty() && allFontsCollection_ &&
            CollectionHasFamily(allFontsCollection_.Get(), requestedFamily)) {
            if (outCollection) *outCollection = allFontsCollection_.Get();
            if (outFamily) *outFamily = requestedFamily;
            if (error) error->clear();
            return true;
        }

        if (outFamily) *outFamily = NormalizeSceneFontFamily(requestedFamily, L"Segoe UI Variable Text");
        if (error) error->clear();
        return true;
    }

    bool Empty() const noexcept { return byAssetId_.empty(); }

    void Reset() noexcept {
        byAssetId_.clear();
        allFontsCollection_.Reset();
        if (loaderRegistered_ && factory_ && loader_) {
            factory_->UnregisterFontCollectionLoader(loader_.Get());
        }
        loaderRegistered_ = false;
        loader_.Reset();
        factory_.Reset();
    }

private:
    struct AssetFontEntry {
        Microsoft::WRL::ComPtr<IDWriteFontCollection> collection;
        std::wstring primaryFamilyName;
    };

    class FileEnumerator final : public IDWriteFontFileEnumerator {
    public:
        FileEnumerator(IDWriteFactory* factory, std::vector<std::wstring> files)
            : factory_(factory), files_(std::move(files)) {}

        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** outObject) override {
            if (!outObject) return E_POINTER;
            *outObject = nullptr;
            if (iid == __uuidof(IUnknown) || iid == __uuidof(IDWriteFontFileEnumerator)) {
                *outObject = static_cast<IDWriteFontFileEnumerator*>(this);
                AddRef();
                return S_OK;
            }
            return E_NOINTERFACE;
        }

        ULONG STDMETHODCALLTYPE AddRef() override {
            return refCount_.fetch_add(1, std::memory_order_relaxed) + 1;
        }

        ULONG STDMETHODCALLTYPE Release() override {
            const ULONG next = refCount_.fetch_sub(1, std::memory_order_acq_rel) - 1;
            if (next == 0) delete this;
            return next;
        }

        HRESULT STDMETHODCALLTYPE MoveNext(BOOL* hasCurrentFile) override {
            if (!hasCurrentFile) return E_POINTER;
            *hasCurrentFile = FALSE;
            currentFile_.Reset();
            if (nextIndex_ >= files_.size()) return S_OK;
            const HRESULT hr = factory_->CreateFontFileReference(
                files_[nextIndex_].c_str(), nullptr, currentFile_.GetAddressOf());
            if (FAILED(hr)) return hr;
            ++nextIndex_;
            *hasCurrentFile = TRUE;
            return S_OK;
        }

        HRESULT STDMETHODCALLTYPE GetCurrentFontFile(IDWriteFontFile** fontFile) override {
            if (!fontFile) return E_POINTER;
            *fontFile = nullptr;
            if (!currentFile_) return E_FAIL;
            *fontFile = currentFile_.Get();
            (*fontFile)->AddRef();
            return S_OK;
        }

    private:
        std::atomic<ULONG> refCount_{1};
        Microsoft::WRL::ComPtr<IDWriteFactory> factory_;
        std::vector<std::wstring> files_;
        std::size_t nextIndex_{0};
        Microsoft::WRL::ComPtr<IDWriteFontFile> currentFile_;
    };

    class CollectionLoader final : public IDWriteFontCollectionLoader {
    public:
        std::uint64_t RegisterKey(std::vector<std::wstring> files) {
            static std::atomic<std::uint64_t> nextKey{1};
            const std::uint64_t key = nextKey.fetch_add(1, std::memory_order_relaxed);
            keyToFiles_.emplace(key, std::move(files));
            return key;
        }

        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** outObject) override {
            if (!outObject) return E_POINTER;
            *outObject = nullptr;
            if (iid == __uuidof(IUnknown) || iid == __uuidof(IDWriteFontCollectionLoader)) {
                *outObject = static_cast<IDWriteFontCollectionLoader*>(this);
                AddRef();
                return S_OK;
            }
            return E_NOINTERFACE;
        }

        ULONG STDMETHODCALLTYPE AddRef() override {
            return refCount_.fetch_add(1, std::memory_order_relaxed) + 1;
        }

        ULONG STDMETHODCALLTYPE Release() override {
            const ULONG next = refCount_.fetch_sub(1, std::memory_order_acq_rel) - 1;
            if (next == 0) delete this;
            return next;
        }

        HRESULT STDMETHODCALLTYPE CreateEnumeratorFromKey(
            IDWriteFactory* factory,
            void const* collectionKey,
            UINT32 collectionKeySize,
            IDWriteFontFileEnumerator** fontFileEnumerator) override {
            if (!fontFileEnumerator) return E_POINTER;
            *fontFileEnumerator = nullptr;
            if (!factory || !collectionKey || collectionKeySize != sizeof(std::uint64_t))
                return E_INVALIDARG;

            std::uint64_t key = 0;
            std::memcpy(&key, collectionKey, sizeof(key));
            const auto it = keyToFiles_.find(key);
            if (it == keyToFiles_.end()) return E_INVALIDARG;

            auto* enumerator = new (std::nothrow) FileEnumerator(factory, it->second);
            if (!enumerator) return E_OUTOFMEMORY;
            *fontFileEnumerator = enumerator;
            return S_OK;
        }

    private:
        std::atomic<ULONG> refCount_{1};
        std::unordered_map<std::uint64_t, std::vector<std::wstring>> keyToFiles_;
    };

    static bool ValidateFontFileOnDisk(
        const std::filesystem::path& path,
        const std::wstring& assetId,
        std::wstring* error) {
        if (!IsSupportedFontExtension(path.wstring())) {
            if (error) *error = L"Font asset must use .ttf, .otf, .ttc, or .otc: " + assetId;
            return false;
        }
        std::ifstream input(path, std::ios::binary);
        if (!input) {
            if (error) *error = L"Cannot open font asset file: " + assetId;
            return false;
        }
        unsigned char magic[4]{};
        input.read(reinterpret_cast<char*>(magic), sizeof(magic));
        if (input.gcount() < 4 || !IsValidFontMagicBytes(magic, 4u)) {
            if (error) *error = L"Font asset file has an invalid or corrupt font header: " + assetId;
            return false;
        }
        return true;
    }

    static bool CollectionHasFamily(IDWriteFontCollection* collection, const std::wstring& family) noexcept {
        if (!collection || family.empty()) return false;
        UINT32 index = 0;
        BOOL exists = FALSE;
        return SUCCEEDED(collection->FindFamilyName(family.c_str(), &index, &exists)) && exists != FALSE;
    }

    static bool ExtractPrimaryFamilyName(IDWriteFontCollection* collection, std::wstring* outName) {
        if (!collection || !outName) return false;
        outName->clear();
        const UINT32 count = collection->GetFontFamilyCount();
        if (count == 0u) return false;

        Microsoft::WRL::ComPtr<IDWriteFontFamily> family;
        if (FAILED(collection->GetFontFamily(0, family.GetAddressOf())) || !family) return false;
        Microsoft::WRL::ComPtr<IDWriteLocalizedStrings> names;
        if (FAILED(family->GetFamilyNames(names.GetAddressOf())) || !names) return false;
        if (names->GetCount() == 0u) return false;

        UINT32 index = 0;
        BOOL exists = FALSE;
        if (FAILED(names->FindLocaleName(L"en-us", &index, &exists)) || !exists) index = 0;
        UINT32 length = 0;
        if (FAILED(names->GetStringLength(index, &length)) || length == 0u) return false;
        std::wstring buffer(static_cast<std::size_t>(length) + 1u, L'\0');
        if (FAILED(names->GetString(index, buffer.data(), length + 1u))) return false;
        buffer.resize(length);
        *outName = std::move(buffer);
        return !outName->empty();
    }

    bool CreateCollectionForFiles(
        std::vector<std::wstring> files,
        IDWriteFontCollection** outCollection,
        std::wstring* error) {
        if (!factory_ || !loader_ || !outCollection) return false;
        const std::uint64_t key = loader_->RegisterKey(std::move(files));
        if (FAILED(factory_->CreateCustomFontCollection(
                loader_.Get(), &key, static_cast<UINT32>(sizeof(key)), outCollection)) ||
            !*outCollection) {
            if (error) *error = L"DirectWrite could not build a private font collection from package font files.";
            return false;
        }
        return true;
    }

    Microsoft::WRL::ComPtr<IDWriteFactory> factory_;
    Microsoft::WRL::ComPtr<CollectionLoader> loader_;
    bool loaderRegistered_{false};
    Microsoft::WRL::ComPtr<IDWriteFontCollection> allFontsCollection_;
    std::unordered_map<std::wstring, AssetFontEntry> byAssetId_;
};

} // namespace whaledesk::content
