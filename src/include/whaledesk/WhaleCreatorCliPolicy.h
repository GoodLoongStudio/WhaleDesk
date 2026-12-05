#pragma once

// Layer 5 (AI Creator Skill): Pure-logic CLI argument parsing and JSON summary
// formatting for optional native `WhaleDesK.exe --validate-package` and
// `--render-preview` hooks used by external strong Agents on Windows.
// Zero Windows headers so it is verified in both Linux and MSVC pure-logic tests.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cwchar>
#include <cwctype>
#include <iomanip>
#include <locale>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace whaledesk::creator {

enum class CreatorCliAction {
    None,
    ValidatePackage,
    RenderPreview,
    PackPackage,
};

struct CreatorCliOptions {
    CreatorCliAction action{CreatorCliAction::None};
    std::wstring packagePath;
    std::wstring outputPath;
    std::vector<float> times{0.0f, 0.5f, 1.2f};
    unsigned width{640};
    unsigned height{360};
};

inline std::wstring LowerCliArg(std::wstring_view s) {
    std::wstring out(s);
    for (wchar_t& ch : out) ch = static_cast<wchar_t>(std::towlower(ch));
    return out;
}

inline std::vector<float> ParsePreviewTimestamps(std::wstring_view csv) {
    std::vector<float> out;
    std::size_t start = 0;
    while (start <= csv.size() && out.size() < 6u) {
        const std::size_t comma = csv.find(L',', start);
        const std::wstring_view tok = (comma == std::wstring_view::npos)
            ? csv.substr(start)
            : csv.substr(start, comma - start);
        if (!tok.empty()) {
            wchar_t* end = nullptr;
            const std::wstring copy(tok);
            const double val = std::wcstod(copy.c_str(), &end);
            if (end && end != copy.c_str() && std::isfinite(val) && val >= 0.0 && val <= 3600.0) {
                out.push_back(static_cast<float>(val));
            }
        }
        if (comma == std::wstring_view::npos) break;
        start = comma + 1u;
    }
    if (out.empty()) out = {0.0f};
    return out;
}

inline CreatorCliOptions ParseCreatorCliArguments(const std::vector<std::wstring>& args) {
    CreatorCliOptions opt;
    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::wstring key = LowerCliArg(args[i]);
        if (key == L"--validate-package" && i + 1 < args.size()) {
            opt.action = CreatorCliAction::ValidatePackage;
            opt.packagePath = args[++i];
        } else if (key == L"--render-preview" && i + 1 < args.size()) {
            opt.action = CreatorCliAction::RenderPreview;
            opt.packagePath = args[++i];
        } else if (key == L"--pack-package" && i + 1 < args.size()) {
            opt.action = CreatorCliAction::PackPackage;
            opt.packagePath = args[++i];
        } else if (key == L"--out" && i + 1 < args.size()) {
            opt.outputPath = args[++i];
        } else if (key == L"--times" && i + 1 < args.size()) {
            opt.times = ParsePreviewTimestamps(args[++i]);
        } else if (key == L"--width" && i + 1 < args.size()) {
            const long v = std::wcstol(args[++i].c_str(), nullptr, 10);
            opt.width = static_cast<unsigned>(std::clamp<long>(v, 64, 1920));
        } else if (key == L"--height" && i + 1 < args.size()) {
            const long v = std::wcstol(args[++i].c_str(), nullptr, 10);
            opt.height = static_cast<unsigned>(std::clamp<long>(v, 64, 1080));
        }
    }
    return opt;
}

inline std::string EscapeCreatorCliJson(std::string_view input) {
    std::string out;
    out.reserve(input.size() + 8u);
    for (unsigned char ch : input) {
        switch (ch) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (ch >= 0x20) out.push_back(static_cast<char>(ch));
            break;
        }
    }
    return out;
}

inline std::string FormatValidatePackageJson(
    bool ok,
    std::string_view backendRoute,
    std::string_view errorUtf8,
    std::string_view gapSummaryUtf8 = {}) {
    std::ostringstream ss;
    ss.imbue(std::locale::classic());
    ss << "{\"ok\":" << (ok ? "true" : "false")
       << ",\"backendRoute\":\"" << EscapeCreatorCliJson(backendRoute) << "\""
       << ",\"error\":\"" << EscapeCreatorCliJson(errorUtf8) << "\""
       << ",\"d2dGapSummary\":\"" << EscapeCreatorCliJson(gapSummaryUtf8) << "\"}";
    return ss.str();
}

} // namespace whaledesk::creator
