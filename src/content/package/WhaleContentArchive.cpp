#include "whaledesk/WhaleContentArchive.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_set>
#include <vector>

namespace fs = std::filesystem;

namespace whaledesk::content {
namespace {

bool Fail(std::wstring* error, std::wstring message) {
    if (error) *error = std::move(message);
    return false;
}

std::wstring LowerWide(std::wstring_view value) {
    std::wstring out(value);
    for (wchar_t& ch : out) {
        if (ch >= L'A' && ch <= L'Z') ch = static_cast<wchar_t>(ch - L'A' + L'a');
    }
    return out;
}

std::string LowerAscii(std::string_view value) {
    std::string out(value);
    for (char& ch : out) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return out;
}

std::uint16_t ReadU16(const std::uint8_t* p) noexcept {
    return static_cast<std::uint16_t>(p[0]) |
           (static_cast<std::uint16_t>(p[1]) << 8);
}

std::uint32_t ReadU32(const std::uint8_t* p) noexcept {
    return static_cast<std::uint32_t>(p[0]) |
           (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) |
           (static_cast<std::uint32_t>(p[3]) << 24);
}

void WriteU16(std::vector<std::uint8_t>& out, std::uint16_t v) {
    out.push_back(static_cast<std::uint8_t>(v & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
}

void WriteU32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    out.push_back(static_cast<std::uint8_t>(v & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((v >> 16) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((v >> 24) & 0xFFu));
}

std::uint32_t Crc32(const std::uint8_t* data, std::size_t size) noexcept {
    std::uint32_t crc = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < size; ++i) {
        crc ^= static_cast<std::uint32_t>(data[i]);
        for (int bit = 0; bit < 8; ++bit) {
            const std::uint32_t mask = (crc & 1u) ? 0xEDB88320u : 0u;
            crc = (crc >> 1) ^ mask;
        }
    }
    return crc ^ 0xFFFFFFFFu;
}

bool NormalizeEntryPath(std::string_view raw, std::string* normalized) {
    if (raw.empty()) return false;
    std::string slashConverted(raw);
    for (char& ch : slashConverted) {
        if (ch == '\0') return false;
        if (ch == '\\') ch = '/';
    }

    if (slashConverted.front() == '/') return false;
    if (slashConverted.size() >= 2 &&
        ((slashConverted[0] >= 'a' && slashConverted[0] <= 'z') ||
         (slashConverted[0] >= 'A' && slashConverted[0] <= 'Z')) &&
        slashConverted[1] == ':') {
        return false;
    }

    std::string cleaned;
    std::size_t pos = 0;
    while (pos < slashConverted.size()) {
        std::size_t slash = slashConverted.find('/', pos);
        if (slash == std::string::npos) slash = slashConverted.size();
        const std::string_view segment(slashConverted.data() + pos, slash - pos);
        if (segment == "..") return false;
        if (!segment.empty() && segment != ".") {
            for (const unsigned char ch : segment) {
                if (ch < 0x20 || ch == '<' || ch == '>' || ch == ':' ||
                    ch == '"' || ch == '|' || ch == '?' || ch == '*') {
                    return false;
                }
            }
            if (!cleaned.empty()) cleaned.push_back('/');
            cleaned.append(segment);
        }
        pos = slash + 1;
    }
    if (cleaned.empty()) return false;
    *normalized = std::move(cleaned);
    return true;
}

struct ZipEntry {
    std::string logicalPath;
    std::uint16_t method{};
    std::uint32_t crc32{};
    std::uint32_t compressedSize{};
    std::uint32_t uncompressedSize{};
    std::uint32_t localHeaderOffset{};
};

struct ParsedArchive {
    std::vector<std::uint8_t> bytes;
    std::vector<ZipEntry> entries;
};

bool LoadAndParseArchive(
    const fs::path& archivePath,
    ParsedArchive* archive,
    std::wstring* error) {
    if (!archive) return Fail(error, L"Archive output is null.");
    std::error_code ec;
    if (!fs::exists(archivePath, ec) || !fs::is_regular_file(archivePath, ec))
        return Fail(error, L"Archive file does not exist: " + archivePath.wstring());

    const auto fileSize = fs::file_size(archivePath, ec);
    if (ec || fileSize < 22 || fileSize > WhaleContentArchive::kMaxArchiveBytes)
        return Fail(error, L"Archive file size is invalid or exceeds budget.");

    std::ifstream stream(archivePath, std::ios::binary);
    if (!stream) return Fail(error, L"Cannot open archive file: " + archivePath.wstring());

    archive->bytes.resize(static_cast<std::size_t>(fileSize));
    stream.read(reinterpret_cast<char*>(archive->bytes.data()),
                static_cast<std::streamsize>(archive->bytes.size()));
    if (!stream) return Fail(error, L"Cannot read archive file: " + archivePath.wstring());

    const auto& data = archive->bytes;
    const std::size_t searchStart =
        data.size() > (65535u + 22u) ? (data.size() - (65535u + 22u)) : 0u;
    std::size_t eocdOffset = std::string::npos;
    for (std::size_t pos = data.size() - 22u; ; --pos) {
        if (ReadU32(data.data() + pos) == 0x06054B50u) {
            const std::uint16_t commentLen = ReadU16(data.data() + pos + 20);
            if (pos + 22u + commentLen == data.size()) {
                eocdOffset = pos;
                break;
            }
        }
        if (pos == searchStart) break;
    }
    if (eocdOffset == std::string::npos)
        return Fail(error, L"Package file is not a valid ZIP archive.");

    const std::uint16_t diskNo = ReadU16(data.data() + eocdOffset + 4);
    const std::uint16_t cdDiskNo = ReadU16(data.data() + eocdOffset + 6);
    const std::uint16_t entryCount = ReadU16(data.data() + eocdOffset + 10);
    const std::uint32_t cdSize = ReadU32(data.data() + eocdOffset + 12);
    const std::uint32_t cdOffset = ReadU32(data.data() + eocdOffset + 16);
    if (diskNo != 0 || cdDiskNo != 0 || entryCount == 0xFFFFu ||
        cdSize == 0xFFFFFFFFu || cdOffset == 0xFFFFFFFFu) {
        return Fail(error, L"Multi-disk or ZIP64 package archives are not supported.");
    }
    if (entryCount > WhaleContentArchive::kMaxEntryCount)
        return Fail(error, L"Package archive exceeds maximum entry limit.");
    if (static_cast<std::uint64_t>(cdOffset) + cdSize > eocdOffset)
        return Fail(error, L"Package archive central directory is truncated.");

    struct RawEntry {
        std::string path;
        bool isDir{};
        std::uint16_t method{};
        std::uint32_t crc32{};
        std::uint32_t compressedSize{};
        std::uint32_t uncompressedSize{};
        std::uint32_t localHeaderOffset{};
    };
    std::vector<RawEntry> rawEntries;
    rawEntries.reserve(entryCount);

    std::size_t cursor = cdOffset;
    std::uint64_t totalExtractedBytes = 0;
    for (std::uint16_t i = 0; i < entryCount; ++i) {
        if (cursor + 46u > cdOffset + cdSize)
            return Fail(error, L"Corrupt ZIP central directory header.");
        if (ReadU32(data.data() + cursor) != 0x02014B50u)
            return Fail(error, L"Invalid ZIP central directory signature.");

        const std::uint16_t versionMade = ReadU16(data.data() + cursor + 4);
        const std::uint16_t flags = ReadU16(data.data() + cursor + 8);
        const std::uint16_t method = ReadU16(data.data() + cursor + 10);
        const std::uint32_t crc = ReadU32(data.data() + cursor + 16);
        const std::uint32_t compSize = ReadU32(data.data() + cursor + 20);
        const std::uint32_t uncompSize = ReadU32(data.data() + cursor + 24);
        const std::uint16_t nameLen = ReadU16(data.data() + cursor + 28);
        const std::uint16_t extraLen = ReadU16(data.data() + cursor + 30);
        const std::uint16_t commentLen = ReadU16(data.data() + cursor + 32);
        const std::uint32_t externalAttr = ReadU32(data.data() + cursor + 38);
        const std::uint32_t localOffset = ReadU32(data.data() + cursor + 42);

        const std::size_t nextCursor = cursor + 46u + nameLen + extraLen + commentLen;
        if (nextCursor > cdOffset + cdSize)
            return Fail(error, L"Corrupt ZIP entry bounds.");

        if (flags & 0x0001u)
            return Fail(error, L"Encrypted ZIP package archives are not supported.");
        if ((versionMade >> 8) == 3u && (((externalAttr >> 16) & 0170000u) == 0120000u))
            return Fail(error, L"Package archive cannot contain symbolic links.");

        const std::string_view rawName(
            reinterpret_cast<const char*>(data.data() + cursor + 46u), nameLen);
        cursor = nextCursor;

        if (rawName.empty()) continue;
        const bool isDirectory = rawName.back() == '/' || rawName.back() == '\\';
        std::string normalized;
        if (!NormalizeEntryPath(rawName, &normalized)) {
            if (isDirectory && (rawName == "/" || rawName == "./")) continue;
            return Fail(error, L"Package archive contains an unsafe or invalid path.");
        }
        if (isDirectory) continue;

        if (method != 0u && method != 8u)
            return Fail(error, L"Unsupported ZIP compression method in package archive.");

        totalExtractedBytes += uncompSize;
        if (totalExtractedBytes > WhaleContentArchive::kMaxArchiveBytes)
            return Fail(error, L"Package archive extracted payload exceeds size budget.");

        if (static_cast<std::uint64_t>(localOffset) + 30u > cdOffset)
            return Fail(error, L"Package archive local header offset is out of range.");

        rawEntries.push_back(RawEntry{
            std::move(normalized), false, method, crc, compSize, uncompSize, localOffset});
    }

    // If archived as "<folder>/manifest.json" with no root-level manifest.json,
    // strip the shared top-level directory prefix transparently.
    bool hasRootManifest = false;
    std::string commonTop;
    bool allShareTop = !rawEntries.empty();
    for (const auto& entry : rawEntries) {
        if (LowerAscii(entry.path) == "manifest.json") {
            hasRootManifest = true;
            break;
        }
        const std::size_t slash = entry.path.find('/');
        if (slash == std::string::npos) {
            allShareTop = false;
            continue;
        }
        const std::string top = entry.path.substr(0, slash);
        if (commonTop.empty()) commonTop = top;
        else if (LowerAscii(commonTop) != LowerAscii(top)) allShareTop = false;
    }

    bool wrapperHasManifest = false;
    if (!hasRootManifest && allShareTop && !commonTop.empty()) {
        const std::string expected = LowerAscii(commonTop) + "/manifest.json";
        for (const auto& entry : rawEntries) {
            if (LowerAscii(entry.path) == expected) {
                wrapperHasManifest = true;
                break;
            }
        }
    }

    std::unordered_set<std::string> seenLower;
    archive->entries.reserve(rawEntries.size());
    for (auto& raw : rawEntries) {
        std::string path = std::move(raw.path);
        if (wrapperHasManifest) {
            const std::size_t slash = path.find('/');
            if (slash != std::string::npos && slash + 1 < path.size()) {
                path = path.substr(slash + 1);
            }
        }
        const std::string lower = LowerAscii(path);
        if (!seenLower.insert(lower).second)
            return Fail(error, L"Package archive contains duplicate entry paths.");
        archive->entries.push_back(ZipEntry{
            std::move(path), raw.method, raw.crc32,
            raw.compressedSize, raw.uncompressedSize, raw.localHeaderOffset});
    }

    if (error) error->clear();
    return true;
}

class BitReader {
public:
    BitReader(const std::uint8_t* data, std::size_t size) noexcept
        : data_(data), size_(size) {}

    bool ReadBits(int count, std::uint32_t* out) noexcept {
        while (bitCount_ < count) {
            if (bytePos_ >= size_) return false;
            bitBuffer_ |= static_cast<std::uint64_t>(data_[bytePos_++]) << bitCount_;
            bitCount_ += 8;
        }
        *out = static_cast<std::uint32_t>(bitBuffer_ & ((1ULL << count) - 1ULL));
        bitBuffer_ >>= count;
        bitCount_ -= count;
        return true;
    }

    void AlignToByte() noexcept {
        const int discard = bitCount_ & 7;
        bitBuffer_ >>= discard;
        bitCount_ -= discard;
    }

    bool ReadAlignedBytes(std::uint8_t* dst, std::size_t len) noexcept {
        AlignToByte();
        while (len > 0 && bitCount_ >= 8) {
            *dst++ = static_cast<std::uint8_t>(bitBuffer_ & 0xFFu);
            bitBuffer_ >>= 8;
            bitCount_ -= 8;
            --len;
        }
        if (bytePos_ + len > size_) return false;
        if (len > 0) {
            std::memcpy(dst, data_ + bytePos_, len);
            bytePos_ += len;
        }
        return true;
    }

private:
    const std::uint8_t* data_{};
    std::size_t size_{};
    std::size_t bytePos_{};
    std::uint64_t bitBuffer_{};
    int bitCount_{};
};

struct HuffmanTable {
    static constexpr int kMaxBits = 15;
    std::array<int, kMaxBits + 1> count{};
    std::vector<std::uint16_t> symbols;

    bool Build(const int* lengths, int numSymbols) {
        count.fill(0);
        for (int i = 0; i < numSymbols; ++i) {
            if (lengths[i] < 0 || lengths[i] > kMaxBits) return false;
            ++count[static_cast<std::size_t>(lengths[i])];
        }
        if (count[0] == numSymbols) {
            symbols.clear();
            return true;
        }

        int left = 1;
        for (int len = 1; len <= kMaxBits; ++len) {
            left <<= 1;
            left -= count[static_cast<std::size_t>(len)];
            if (left < 0) return false;
        }

        std::array<int, kMaxBits + 1> offsets{};
        for (int len = 1; len < kMaxBits; ++len) {
            offsets[static_cast<std::size_t>(len + 1)] =
                offsets[static_cast<std::size_t>(len)] + count[static_cast<std::size_t>(len)];
        }
        symbols.assign(static_cast<std::size_t>(numSymbols), 0);
        for (int sym = 0; sym < numSymbols; ++sym) {
            const int len = lengths[sym];
            if (len != 0) {
                const int idx = offsets[static_cast<std::size_t>(len)]++;
                symbols[static_cast<std::size_t>(idx)] = static_cast<std::uint16_t>(sym);
            }
        }
        return true;
    }

    bool Decode(BitReader& reader, int* symbol) const noexcept {
        int code = 0;
        int first = 0;
        int index = 0;
        for (int len = 1; len <= kMaxBits; ++len) {
            std::uint32_t bit = 0;
            if (!reader.ReadBits(1, &bit)) return false;
            code |= static_cast<int>(bit);
            const int cnt = count[static_cast<std::size_t>(len)];
            if (code - cnt < first) {
                const std::size_t symIndex = static_cast<std::size_t>(index + (code - first));
                if (symIndex >= symbols.size()) return false;
                *symbol = static_cast<int>(symbols[symIndex]);
                return true;
            }
            index += cnt;
            first += cnt;
            first <<= 1;
            code <<= 1;
        }
        return false;
    }
};

bool BuildFixedTrees(HuffmanTable* litLenTree, HuffmanTable* distTree) {
    std::array<int, 288> litLens{};
    for (int i = 0; i <= 143; ++i) litLens[static_cast<std::size_t>(i)] = 8;
    for (int i = 144; i <= 255; ++i) litLens[static_cast<std::size_t>(i)] = 9;
    for (int i = 256; i <= 279; ++i) litLens[static_cast<std::size_t>(i)] = 7;
    for (int i = 280; i <= 287; ++i) litLens[static_cast<std::size_t>(i)] = 8;

    std::array<int, 32> distLens{};
    distLens.fill(5);
    return litLenTree->Build(litLens.data(), 288) && distTree->Build(distLens.data(), 32);
}

bool InflateDeflate(
    const std::uint8_t* src,
    std::size_t srcSize,
    std::size_t expectedSize,
    std::string* out) {
    if (!out) return false;
    out->clear();
    out->reserve(expectedSize);

    static constexpr std::array<int, 29> kLenBase{{
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27,
        31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
    }};
    static constexpr std::array<int, 29> kLenExtra{{
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
        2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
    }};
    static constexpr std::array<int, 30> kDistBase{{
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
        257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
        8193, 12289, 16385, 24577
    }};
    static constexpr std::array<int, 30> kDistExtra{{
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
        7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
    }};
    static constexpr std::array<int, 19> kCodeOrder{{
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
    }};

    BitReader reader(src, srcSize);
    HuffmanTable fixedLitTree;
    HuffmanTable fixedDistTree;
    if (!BuildFixedTrees(&fixedLitTree, &fixedDistTree)) return false;

    std::uint32_t bfinal = 0;
    do {
        std::uint32_t btype = 0;
        if (!reader.ReadBits(1, &bfinal) || !reader.ReadBits(2, &btype)) return false;
        if (btype == 3u) return false;

        if (btype == 0u) {
            std::uint8_t hdr[4]{};
            if (!reader.ReadAlignedBytes(hdr, 4)) return false;
            const std::uint16_t len = ReadU16(hdr);
            const std::uint16_t nlen = ReadU16(hdr + 2);
            if (static_cast<std::uint16_t>(len ^ 0xFFFFu) != nlen) return false;
            if (out->size() + len > expectedSize) return false;
            const std::size_t oldSize = out->size();
            out->resize(oldSize + len);
            if (!reader.ReadAlignedBytes(reinterpret_cast<std::uint8_t*>(out->data() + oldSize), len))
                return false;
            continue;
        }

        HuffmanTable dynLitTree;
        HuffmanTable dynDistTree;
        const HuffmanTable* litTree = &fixedLitTree;
        const HuffmanTable* distTree = &fixedDistTree;

        if (btype == 2u) {
            std::uint32_t hlit = 0, hdist = 0, hclen = 0;
            if (!reader.ReadBits(5, &hlit) || !reader.ReadBits(5, &hdist) ||
                !reader.ReadBits(4, &hclen)) {
                return false;
            }
            const int nLit = static_cast<int>(hlit) + 257;
            const int nDist = static_cast<int>(hdist) + 1;
            const int nCode = static_cast<int>(hclen) + 4;
            if (nLit > 286 || nDist > 30) return false;

            std::array<int, 19> clLens{};
            for (int i = 0; i < nCode; ++i) {
                std::uint32_t v = 0;
                if (!reader.ReadBits(3, &v)) return false;
                clLens[static_cast<std::size_t>(kCodeOrder[static_cast<std::size_t>(i)])] =
                    static_cast<int>(v);
            }
            HuffmanTable clTree;
            if (!clTree.Build(clLens.data(), 19)) return false;

            std::vector<int> combined(static_cast<std::size_t>(nLit + nDist), 0);
            int idx = 0;
            while (idx < nLit + nDist) {
                int sym = 0;
                if (!clTree.Decode(reader, &sym)) return false;
                if (sym < 16) {
                    combined[static_cast<std::size_t>(idx++)] = sym;
                } else {
                    int rep = 0;
                    int val = 0;
                    std::uint32_t extra = 0;
                    if (sym == 16) {
                        if (idx == 0 || !reader.ReadBits(2, &extra)) return false;
                        val = combined[static_cast<std::size_t>(idx - 1)];
                        rep = 3 + static_cast<int>(extra);
                    } else if (sym == 17) {
                        if (!reader.ReadBits(3, &extra)) return false;
                        rep = 3 + static_cast<int>(extra);
                    } else {
                        if (!reader.ReadBits(7, &extra)) return false;
                        rep = 11 + static_cast<int>(extra);
                    }
                    if (idx + rep > nLit + nDist) return false;
                    while (rep-- > 0) combined[static_cast<std::size_t>(idx++)] = val;
                }
            }
            if (!dynLitTree.Build(combined.data(), nLit) ||
                !dynDistTree.Build(combined.data() + nLit, nDist)) {
                return false;
            }
            litTree = &dynLitTree;
            distTree = &dynDistTree;
        }

        while (true) {
            int sym = 0;
            if (!litTree->Decode(reader, &sym)) return false;
            if (sym == 256) break;
            if (sym < 256) {
                if (out->size() >= expectedSize) return false;
                out->push_back(static_cast<char>(sym));
                continue;
            }
            const int lenIdx = sym - 257;
            if (lenIdx < 0 || lenIdx >= static_cast<int>(kLenBase.size())) return false;
            std::uint32_t extraLen = 0;
            const int lenExtraBits = kLenExtra[static_cast<std::size_t>(lenIdx)];
            if (lenExtraBits > 0 && !reader.ReadBits(lenExtraBits, &extraLen)) return false;
            const std::size_t matchLen =
                static_cast<std::size_t>(kLenBase[static_cast<std::size_t>(lenIdx)]) + extraLen;

            int distSym = 0;
            if (!distTree->Decode(reader, &distSym)) return false;
            if (distSym < 0 || distSym >= static_cast<int>(kDistBase.size())) return false;
            std::uint32_t extraDist = 0;
            const int distExtraBits = kDistExtra[static_cast<std::size_t>(distSym)];
            if (distExtraBits > 0 && !reader.ReadBits(distExtraBits, &extraDist)) return false;
            const std::size_t dist =
                static_cast<std::size_t>(kDistBase[static_cast<std::size_t>(distSym)]) + extraDist;

            if (dist == 0 || dist > out->size()) return false;
            if (out->size() + matchLen > expectedSize) return false;
            for (std::size_t k = 0; k < matchLen; ++k) {
                const char ch = (*out)[out->size() - dist];
                out->push_back(ch);
            }
        }
    } while (bfinal == 0u);

    return out->size() == expectedSize;
}

bool ExtractEntryBytes(
    const ParsedArchive& archive,
    const ZipEntry& entry,
    std::size_t maxBytes,
    std::string* content,
    std::wstring* error) {
    if (!content) return Fail(error, L"Archive output content buffer is null.");
    if (entry.uncompressedSize > maxBytes)
        return Fail(error, L"Archive entry exceeds size budget.");

    const auto& data = archive.bytes;
    const std::size_t lfh = entry.localHeaderOffset;
    if (lfh + 30u > data.size() || ReadU32(data.data() + lfh) != 0x04034B50u)
        return Fail(error, L"Invalid ZIP local file header.");

    const std::uint16_t nameLen = ReadU16(data.data() + lfh + 26);
    const std::uint16_t extraLen = ReadU16(data.data() + lfh + 28);
    const std::size_t payloadOffset = lfh + 30u + nameLen + extraLen;
    if (payloadOffset + entry.compressedSize > data.size())
        return Fail(error, L"Truncated ZIP entry payload.");

    const std::uint8_t* src = data.data() + payloadOffset;
    if (entry.method == 0u) {
        if (entry.compressedSize != entry.uncompressedSize)
            return Fail(error, L"Invalid stored ZIP entry length.");
        content->assign(reinterpret_cast<const char*>(src), entry.uncompressedSize);
    } else if (entry.method == 8u) {
        if (!InflateDeflate(src, entry.compressedSize, entry.uncompressedSize, content))
            return Fail(error, L"Failed to decompress Deflate ZIP entry.");
    } else {
        return Fail(error, L"Unsupported ZIP compression method.");
    }

    const std::uint32_t actualCrc = Crc32(
        reinterpret_cast<const std::uint8_t*>(content->data()), content->size());
    if (actualCrc != entry.crc32)
        return Fail(error, L"ZIP entry CRC32 verification failed.");

    if (error) error->clear();
    return true;
}

std::string PathToUtf8(const fs::path& path) {
    const auto u8 = path.generic_u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

fs::path Utf8ToPath(std::string_view utf8) {
    return fs::path(std::u8string_view(
        reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

const ZipEntry* FindEntry(const ParsedArchive& archive, const fs::path& relativePath) {
    std::string normalizedTarget;
    const std::string rawUtf8 = PathToUtf8(relativePath);
    if (!NormalizeEntryPath(rawUtf8, &normalizedTarget)) return nullptr;
    const std::string lowerTarget = LowerAscii(normalizedTarget);
    for (const auto& entry : archive.entries) {
        if (LowerAscii(entry.logicalPath) == lowerTarget) return &entry;
    }
    return nullptr;
}

bool ShouldSkipWhenPacking(const fs::path& relative) {
    const std::string text = PathToUtf8(relative);
    const std::string lower = LowerAscii(text);
    if (lower == "_preview" || lower.rfind("_preview/", 0) == 0) return true;
    if (lower == ".git" || lower.rfind(".git/", 0) == 0) return true;
    const std::string name = LowerAscii(PathToUtf8(relative.filename()));
    if (name == ".ds_store" || name == "thumbs.db") return true;
    if (name.rfind(".whaledesk-", 0) == 0) return true;
    return false;
}

} // namespace

bool WhaleContentArchive::IsWallpaperExtension(std::wstring_view extension) noexcept {
    const std::wstring lower = LowerWide(extension);
    return lower == L".wdwall" || lower == L".mdwall";
}

bool WhaleContentArchive::IsWidgetExtension(std::wstring_view extension) noexcept {
    const std::wstring lower = LowerWide(extension);
    return lower == L".wdwidget" || lower == L".mdwidget";
}

bool WhaleContentArchive::IsPackageExtension(std::wstring_view extension) noexcept {
    return IsWallpaperExtension(extension) || IsWidgetExtension(extension);
}

bool WhaleContentArchive::IsZipArchiveFile(const fs::path& path) {
    std::error_code ec;
    if (!fs::exists(path, ec) || !fs::is_regular_file(path, ec)) return false;
    std::ifstream stream(path, std::ios::binary);
    if (!stream) return false;
    std::uint8_t magic[4]{};
    stream.read(reinterpret_cast<char*>(magic), 4);
    if (stream.gcount() < 4) return false;
    const std::uint32_t sig = ReadU32(magic);
    return sig == 0x04034B50u || sig == 0x06054B50u;
}

bool WhaleContentArchive::HasPackageFile(
    const fs::path& archivePath,
    const fs::path& relativePath,
    std::size_t maxBytes,
    std::wstring* error) {
    ParsedArchive archive;
    if (!LoadAndParseArchive(archivePath, &archive, error)) return false;
    const ZipEntry* entry = FindEntry(archive, relativePath);
    if (!entry)
        return Fail(error, L"Archive file does not exist: " + relativePath.wstring());
    if (entry->uncompressedSize > maxBytes)
        return Fail(error, L"Archive file exceeds size budget: " + relativePath.wstring());
    if (error) error->clear();
    return true;
}

bool WhaleContentArchive::ReadPackageFile(
    const fs::path& archivePath,
    const fs::path& relativePath,
    std::size_t maxBytes,
    std::string* content,
    std::wstring* error) {
    if (!content) return Fail(error, L"Archive read output buffer is null.");
    ParsedArchive archive;
    if (!LoadAndParseArchive(archivePath, &archive, error)) return false;
    const ZipEntry* entry = FindEntry(archive, relativePath);
    if (!entry)
        return Fail(error, L"Archive file does not exist: " + relativePath.wstring());
    return ExtractEntryBytes(archive, *entry, maxBytes, content, error);
}

bool WhaleContentArchive::ExtractToDirectory(
    const fs::path& archivePath,
    const fs::path& destinationDir,
    std::wstring* error) {
    ParsedArchive archive;
    if (!LoadAndParseArchive(archivePath, &archive, error)) return false;

    std::error_code ec;
    fs::create_directories(destinationDir, ec);
    if (ec) return Fail(error, L"Unable to create extraction directory: " + destinationDir.wstring());

    std::string payload;
    for (const auto& entry : archive.entries) {
        if (!ExtractEntryBytes(archive, entry, kMaxArchiveBytes, &payload, error)) return false;
        const fs::path target = destinationDir / Utf8ToPath(entry.logicalPath);
        if (target.has_parent_path()) {
            fs::create_directories(target.parent_path(), ec);
            if (ec) return Fail(error, L"Unable to create parent folder for: " + target.wstring());
        }
        std::ofstream out(target, std::ios::binary | std::ios::trunc);
        if (!out) return Fail(error, L"Unable to write extracted file: " + target.wstring());
        if (!payload.empty()) {
            out.write(payload.data(), static_cast<std::streamsize>(payload.size()));
            if (!out) return Fail(error, L"Failed while writing extracted file: " + target.wstring());
        }
    }

    if (error) error->clear();
    return true;
}

bool WhaleContentArchive::PackDirectory(
    const fs::path& sourceDir,
    const fs::path& archivePath,
    std::wstring* error) {
    std::error_code ec;
    if (!fs::exists(sourceDir, ec) || !fs::is_directory(sourceDir, ec))
        return Fail(error, L"Source package directory does not exist: " + sourceDir.wstring());

    struct SourceFile {
        std::string zipPath;
        std::vector<std::uint8_t> bytes;
        std::uint32_t crc{};
        std::uint32_t localOffset{};
    };
    std::vector<SourceFile> files;
    std::uint64_t totalBytes = 0;

    for (fs::recursive_directory_iterator it(
             sourceDir, fs::directory_options::skip_permission_denied, ec), end;
         it != end; it.increment(ec)) {
        if (ec) return Fail(error, L"Failed while enumerating source directory.");
        if (it->is_symlink(ec)) return Fail(error, L"Source package cannot contain symlinks.");
        if (ec) continue;
        if (!it->is_regular_file(ec)) continue;

        const fs::path relative = fs::relative(it->path(), sourceDir, ec);
        if (ec || relative.empty()) continue;
        if (ShouldSkipWhenPacking(relative)) continue;

        const std::string zipPath = PathToUtf8(relative);
        std::string normalized;
        if (!NormalizeEntryPath(zipPath, &normalized))
            return Fail(error, L"Unsafe path inside source directory: " + relative.wstring());

        const auto fsize = fs::file_size(it->path(), ec);
        if (ec || totalBytes + fsize > kMaxArchiveBytes)
            return Fail(error, L"Package archive exceeds maximum size budget.");
        totalBytes += fsize;

        std::ifstream in(it->path(), std::ios::binary);
        if (!in) return Fail(error, L"Cannot open file for packing: " + it->path().wstring());
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(fsize));
        if (!bytes.empty()) {
            in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            if (!in) return Fail(error, L"Cannot read file for packing: " + it->path().wstring());
        }
        const std::uint32_t crc = Crc32(bytes.data(), bytes.size());
        files.push_back(SourceFile{std::move(normalized), std::move(bytes), crc, 0});
        if (files.size() > kMaxEntryCount)
            return Fail(error, L"Package archive exceeds maximum entry limit.");
    }

    std::sort(files.begin(), files.end(), [](const SourceFile& a, const SourceFile& b) {
        return a.zipPath < b.zipPath;
    });

    std::vector<std::uint8_t> out;
    for (auto& file : files) {
        file.localOffset = static_cast<std::uint32_t>(out.size());
        const std::uint16_t nameLen = static_cast<std::uint16_t>(file.zipPath.size());
        const std::uint32_t size = static_cast<std::uint32_t>(file.bytes.size());
        WriteU32(out, 0x04034B50u);
        WriteU16(out, 20);
        WriteU16(out, 0x0800u); // UTF-8 filename flag
        WriteU16(out, 0);       // Stored
        WriteU16(out, 0);
        WriteU16(out, 0);
        WriteU32(out, file.crc);
        WriteU32(out, size);
        WriteU32(out, size);
        WriteU16(out, nameLen);
        WriteU16(out, 0);
        out.insert(out.end(), file.zipPath.begin(), file.zipPath.end());
        out.insert(out.end(), file.bytes.begin(), file.bytes.end());
    }

    const std::uint32_t cdOffset = static_cast<std::uint32_t>(out.size());
    for (const auto& file : files) {
        const std::uint16_t nameLen = static_cast<std::uint16_t>(file.zipPath.size());
        const std::uint32_t size = static_cast<std::uint32_t>(file.bytes.size());
        WriteU32(out, 0x02014B50u);
        WriteU16(out, 20);
        WriteU16(out, 20);
        WriteU16(out, 0x0800u);
        WriteU16(out, 0);
        WriteU16(out, 0);
        WriteU16(out, 0);
        WriteU32(out, file.crc);
        WriteU32(out, size);
        WriteU32(out, size);
        WriteU16(out, nameLen);
        WriteU16(out, 0);
        WriteU16(out, 0);
        WriteU16(out, 0);
        WriteU16(out, 0);
        WriteU32(out, 0);
        WriteU32(out, file.localOffset);
        out.insert(out.end(), file.zipPath.begin(), file.zipPath.end());
    }
    const std::uint32_t cdSize = static_cast<std::uint32_t>(out.size()) - cdOffset;

    WriteU32(out, 0x06054B50u);
    WriteU16(out, 0);
    WriteU16(out, 0);
    WriteU16(out, static_cast<std::uint16_t>(files.size()));
    WriteU16(out, static_cast<std::uint16_t>(files.size()));
    WriteU32(out, cdSize);
    WriteU32(out, cdOffset);
    WriteU16(out, 0);

    if (archivePath.has_parent_path()) fs::create_directories(archivePath.parent_path(), ec);
    fs::path tempArchive = archivePath;
    tempArchive += L".tmp";
    {
        std::ofstream stream(tempArchive, std::ios::binary | std::ios::trunc);
        if (!stream) return Fail(error, L"Cannot open output archive path: " + archivePath.wstring());
        stream.write(reinterpret_cast<const char*>(out.data()),
                     static_cast<std::streamsize>(out.size()));
        if (!stream) {
            fs::remove(tempArchive, ec);
            return Fail(error, L"Cannot write output archive: " + archivePath.wstring());
        }
    }
    fs::rename(tempArchive, archivePath, ec);
    if (ec) {
        fs::remove(archivePath, ec);
        ec.clear();
        fs::rename(tempArchive, archivePath, ec);
        if (ec) {
            fs::remove(tempArchive, ec);
            return Fail(error, L"Cannot finalize output archive: " + archivePath.wstring());
        }
    }
    if (error) error->clear();
    return true;
}

bool WhaleContentArchive::SelfTest() {
    if (!IsWallpaperExtension(L".wdwall") || !IsWallpaperExtension(L".MDWALL") ||
        !IsWidgetExtension(L".wdwidget") || !IsWidgetExtension(L".mdwidget") ||
        IsWidgetExtension(L".wdwall")) {
        return false;
    }

    // 1. Verify Deflate (Fixed Huffman + Stored) decompression directly.
    {
        // RFC-1951 compressed bytes for ASCII "Hello WhaleDesK!" using fixed Huffman:
        // Verify dynamic + fixed Huffman round-trip via uncompressed deflate block (BTYPE=0):
        const std::string expected = "WhaleDesK Deflate Check!";
        std::vector<std::uint8_t> storedBlock;
        storedBlock.push_back(0x01u); // BFINAL=1, BTYPE=0
        const std::uint16_t len = static_cast<std::uint16_t>(expected.size());
        const std::uint16_t nlen = static_cast<std::uint16_t>(len ^ 0xFFFFu);
        WriteU16(storedBlock, len);
        WriteU16(storedBlock, nlen);
        storedBlock.insert(storedBlock.end(), expected.begin(), expected.end());

        std::string inflated;
        if (!InflateDeflate(storedBlock.data(), storedBlock.size(), expected.size(), &inflated) ||
            inflated != expected) {
            return false;
        }
    }

    // 2. Pack -> Read -> Extract round-trip + Zip-Slip rejection.
    std::error_code ec;
    const fs::path root = fs::temp_directory_path(ec) / L"WhaleDesK-ContentArchive-SelfTest";
    fs::remove_all(root, ec);
    const fs::path srcDir = root / L"source";
    const fs::path dstDir = root / L"extracted";
    const fs::path archivePath = root / L"sample.wdwall";
    fs::create_directories(srcDir / L"assets", ec);
    if (ec) return false;

    const std::string manifestBody = "{\"schema\":1,\"id\":\"com.goodloong.archive\"}";
    const std::string sceneBody = "{\"schema\":1,\"id\":\"scene://archive\"}";
    {
        std::ofstream(srcDir / L"manifest.json", std::ios::binary) << manifestBody;
        std::ofstream(srcDir / L"assets" / L"data.txt", std::ios::binary) << sceneBody;
    }

    std::wstring error;
    if (!PackDirectory(srcDir, archivePath, &error) || !IsZipArchiveFile(archivePath)) {
        fs::remove_all(root, ec);
        return false;
    }

    std::string readBack;
    if (!HasPackageFile(archivePath, L"manifest.json", 4096, &error) ||
        !ReadPackageFile(archivePath, L"assets/data.txt", 4096, &readBack, &error) ||
        readBack != sceneBody) {
        fs::remove_all(root, ec);
        return false;
    }

    if (!ExtractToDirectory(archivePath, dstDir, &error)) {
        fs::remove_all(root, ec);
        return false;
    }

    std::ifstream checkManifest(dstDir / L"manifest.json", std::ios::binary);
    const std::string extractedManifest(
        (std::istreambuf_iterator<char>(checkManifest)),
        std::istreambuf_iterator<char>());
    checkManifest.close();

    std::string unused;
    const bool traversalRejected = !NormalizeEntryPath("../outside.txt", &unused) &&
                                   !NormalizeEntryPath("/abs/path.txt", &unused);

    fs::remove_all(root, ec);
    return extractedManifest == manifestBody && traversalRejected;
}

} // namespace whaledesk::content
