#pragma once

// WE-C6: Pure-logic Web wallpaper user parameter schema, overrides persistence,
// reset, and WE-compatible properties JSON envelope builder. Zero Windows headers
// so it is verified in both Linux pure-logic and MSVC tests.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cwctype>
#include <iomanip>
#include <locale>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace whaledesk::wallpaper {

enum class WebParameterType {
    Float,
    Int,
    Bool,
    Color,
    String,
};

struct WebParameterEntry {
    std::string id;
    std::string label;
    WebParameterType type{WebParameterType::String};
    double numberValue{0.0};
    double defaultNumber{0.0};
    double minValue{0.0};
    double maxValue{1.0};
    double stepValue{0.1};
    bool hasRange{false};
    bool boolValue{false};
    bool defaultBool{false};
    std::string textValue;
    std::string defaultText;
};

struct WebParameterDocument {
    std::vector<WebParameterEntry> entries;

    WebParameterEntry* Find(std::string_view id) noexcept {
        for (auto& e : entries) if (e.id == id) return &e;
        return nullptr;
    }
    const WebParameterEntry* Find(std::string_view id) const noexcept {
        for (const auto& e : entries) if (e.id == id) return &e;
        return nullptr;
    }
};

namespace detail {

struct MiniJson {
    enum class Kind { Null, Bool, Number, String, Array, Object };
    Kind kind{Kind::Null};
    bool boolean{};
    double number{};
    std::string str;
    std::vector<MiniJson> arr;
    std::vector<std::pair<std::string, MiniJson>> obj;

    const MiniJson* Find(std::string_view key) const noexcept {
        if (kind != Kind::Object) return nullptr;
        for (const auto& [k, v] : obj) if (k == key) return &v;
        return nullptr;
    }
};

class MiniJsonParser {
public:
    explicit MiniJsonParser(std::string_view src) : src_(src) {}

    bool Parse(MiniJson* out) {
        if (!out) return false;
        SkipWs();
        if (!ParseValue(out, 0)) return false;
        SkipWs();
        return pos_ == src_.size();
    }

private:
    void SkipWs() noexcept {
        while (pos_ < src_.size() &&
               (src_[pos_] == ' ' || src_[pos_] == '\t' || src_[pos_] == '\r' || src_[pos_] == '\n')) {
            ++pos_;
        }
    }

    bool ParseValue(MiniJson* out, int depth) {
        if (depth > 32) return false;
        SkipWs();
        if (pos_ >= src_.size()) return false;
        const char ch = src_[pos_];
        if (ch == '{') return ParseObject(out, depth + 1);
        if (ch == '[') return ParseArray(out, depth + 1);
        if (ch == '"') {
            out->kind = MiniJson::Kind::String;
            return ParseString(&out->str);
        }
        if (ch == 't' && src_.substr(pos_, 4) == "true") {
            pos_ += 4;
            out->kind = MiniJson::Kind::Bool;
            out->boolean = true;
            return true;
        }
        if (ch == 'f' && src_.substr(pos_, 5) == "false") {
            pos_ += 5;
            out->kind = MiniJson::Kind::Bool;
            out->boolean = false;
            return true;
        }
        if (ch == 'n' && src_.substr(pos_, 4) == "null") {
            pos_ += 4;
            out->kind = MiniJson::Kind::Null;
            return true;
        }
        return ParseNumber(out);
    }

    bool ParseString(std::string* out) {
        if (pos_ >= src_.size() || src_[pos_] != '"') return false;
        ++pos_;
        out->clear();
        while (pos_ < src_.size()) {
            const char ch = src_[pos_++];
            if (ch == '"') return true;
            if (ch == '\\') {
                if (pos_ >= src_.size()) return false;
                const char esc = src_[pos_++];
                switch (esc) {
                case '"': out->push_back('"'); break;
                case '\\': out->push_back('\\'); break;
                case '/': out->push_back('/'); break;
                case 'b': out->push_back('\b'); break;
                case 'f': out->push_back('\f'); break;
                case 'n': out->push_back('\n'); break;
                case 'r': out->push_back('\r'); break;
                case 't': out->push_back('\t'); break;
                case 'u':
                    if (pos_ + 4 > src_.size()) return false;
                    pos_ += 4;
                    out->push_back('?');
                    break;
                default: return false;
                }
            } else {
                out->push_back(ch);
            }
        }
        return false;
    }

    bool ParseNumber(MiniJson* out) {
        const std::size_t start = pos_;
        if (pos_ < src_.size() && src_[pos_] == '-') ++pos_;
        bool digits = false;
        while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') {
            digits = true;
            ++pos_;
        }
        if (!digits) return false;
        if (pos_ < src_.size() && src_[pos_] == '.') {
            ++pos_;
            bool frac = false;
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') {
                frac = true;
                ++pos_;
            }
            if (!frac) return false;
        }
        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) ++pos_;
            bool expDigits = false;
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') {
                expDigits = true;
                ++pos_;
            }
            if (!expDigits) return false;
        }
        try {
            const std::string token(src_.substr(start, pos_ - start));
            std::istringstream ss(token);
            ss.imbue(std::locale::classic());
            double val = 0.0;
            ss >> val;
            if (!std::isfinite(val)) return false;
            out->kind = MiniJson::Kind::Number;
            out->number = val;
            return true;
        } catch (...) {
            return false;
        }
    }

    bool ParseArray(MiniJson* out, int depth) {
        ++pos_;
        out->kind = MiniJson::Kind::Array;
        out->arr.clear();
        SkipWs();
        if (pos_ < src_.size() && src_[pos_] == ']') {
            ++pos_;
            return true;
        }
        while (pos_ < src_.size()) {
            MiniJson item;
            if (!ParseValue(&item, depth)) return false;
            out->arr.push_back(std::move(item));
            SkipWs();
            if (pos_ < src_.size() && src_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (pos_ < src_.size() && src_[pos_] == ']') {
                ++pos_;
                return true;
            }
            return false;
        }
        return false;
    }

    bool ParseObject(MiniJson* out, int depth) {
        ++pos_;
        out->kind = MiniJson::Kind::Object;
        out->obj.clear();
        SkipWs();
        if (pos_ < src_.size() && src_[pos_] == '}') {
            ++pos_;
            return true;
        }
        while (pos_ < src_.size()) {
            SkipWs();
            std::string key;
            if (!ParseString(&key)) return false;
            SkipWs();
            if (pos_ >= src_.size() || src_[pos_] != ':') return false;
            ++pos_;
            MiniJson val;
            if (!ParseValue(&val, depth)) return false;
            out->obj.emplace_back(std::move(key), std::move(val));
            SkipWs();
            if (pos_ < src_.size() && src_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (pos_ < src_.size() && src_[pos_] == '}') {
                ++pos_;
                return true;
            }
            return false;
        }
        return false;
    }

    std::string_view src_;
    std::size_t pos_{0};
};

inline std::string EscapeJsonString(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    static constexpr char kHex[] = "0123456789abcdef";
    for (unsigned char ch : s) {
        switch (ch) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (ch < 0x20) {
                out += "\\u00";
                out.push_back(kHex[(ch >> 4) & 0xF]);
                out.push_back(kHex[ch & 0xF]);
            } else {
                out.push_back(static_cast<char>(ch));
            }
            break;
        }
    }
    return out;
}

inline std::string FormatJsonNumber(double value) {
    std::ostringstream ss;
    ss.imbue(std::locale::classic());
    ss << std::setprecision(6) << (std::isfinite(value) ? value : 0.0);
    return ss.str();
}

inline std::string ShortKeyForId(std::string_view id) {
    constexpr std::string_view prefix = "param://";
    if (id.size() > prefix.size() && id.substr(0, prefix.size()) == prefix)
        return std::string(id.substr(prefix.size()));
    return std::string(id);
}

inline std::string ColorArrayToSpaceRgb(const MiniJson& arr) {
    if (arr.kind != MiniJson::Kind::Array || arr.arr.size() < 3) return "1 1 1";
    auto chan = [&](std::size_t i) {
        if (arr.arr[i].kind != MiniJson::Kind::Number || !std::isfinite(arr.arr[i].number)) return 1.0;
        return std::clamp(arr.arr[i].number, 0.0, 1.0);
    };
    return FormatJsonNumber(chan(0)) + " " + FormatJsonNumber(chan(1)) + " " + FormatJsonNumber(chan(2));
}

inline void ClampEntryValue(WebParameterEntry& e) noexcept {
    if (e.type == WebParameterType::Float || e.type == WebParameterType::Int) {
        if (!std::isfinite(e.numberValue)) e.numberValue = e.defaultNumber;
        if (e.hasRange && e.maxValue >= e.minValue) {
            e.numberValue = std::clamp(e.numberValue, e.minValue, e.maxValue);
        }
        if (e.type == WebParameterType::Int) {
            e.numberValue = std::round(e.numberValue);
        }
    }
}

} // namespace detail

inline std::wstring SanitizeWebParamFileKey(std::wstring_view itemId) {
    std::wstring key(itemId);
    if (key.empty()) key = L"web";
    for (wchar_t& ch : key) {
        if (!(std::iswalnum(ch) || ch == L'-' || ch == L'_')) ch = L'_';
    }
    if (key.size() > 80) key.resize(80);
    return key;
}

// Parses either WhaleDesK `parameters.json` or Wallpaper Engine `project.json`.
inline bool ParseWebParameterSchema(std::string_view jsonUtf8, WebParameterDocument* out) {
    if (!out) return false;
    out->entries.clear();
    if (jsonUtf8.empty()) return false;

    detail::MiniJson root;
    detail::MiniJsonParser parser(jsonUtf8);
    if (!parser.Parse(&root) || root.kind != detail::MiniJson::Kind::Object) return false;

    // Format 1: WhaleDesK parameters.json -> { "schema": 1, "parameters": [ ... ] }
    if (const auto* params = root.Find("parameters"); params && params->kind == detail::MiniJson::Kind::Array) {
        for (const auto& item : params->arr) {
            if (item.kind != detail::MiniJson::Kind::Object) continue;
            const auto* idNode = item.Find("id");
            const auto* typeNode = item.Find("type");
            if (!idNode || idNode->kind != detail::MiniJson::Kind::String || idNode->str.empty()) continue;
            if (!typeNode || typeNode->kind != detail::MiniJson::Kind::String) continue;

            WebParameterEntry entry;
            entry.id = detail::ShortKeyForId(idNode->str);
            entry.label = entry.id;
            if (const auto* lbl = item.Find("label"); lbl && lbl->kind == detail::MiniJson::Kind::String && !lbl->str.empty())
                entry.label = lbl->str;

            const auto* defNode = item.Find("default");
            if (typeNode->str == "float" || typeNode->str == "slider") {
                entry.type = WebParameterType::Float;
                if (defNode && defNode->kind == detail::MiniJson::Kind::Number) entry.defaultNumber = defNode->number;
                entry.numberValue = entry.defaultNumber;
            } else if (typeNode->str == "int") {
                entry.type = WebParameterType::Int;
                if (defNode && defNode->kind == detail::MiniJson::Kind::Number) entry.defaultNumber = std::round(defNode->number);
                entry.numberValue = entry.defaultNumber;
            } else if (typeNode->str == "bool") {
                entry.type = WebParameterType::Bool;
                if (defNode && defNode->kind == detail::MiniJson::Kind::Bool) entry.defaultBool = defNode->boolean;
                entry.boolValue = entry.defaultBool;
            } else if (typeNode->str == "color") {
                entry.type = WebParameterType::Color;
                if (defNode && defNode->kind == detail::MiniJson::Kind::String) entry.defaultText = defNode->str;
                else if (defNode && defNode->kind == detail::MiniJson::Kind::Array) entry.defaultText = detail::ColorArrayToSpaceRgb(*defNode);
                else entry.defaultText = "1 1 1";
                entry.textValue = entry.defaultText;
            } else if (typeNode->str == "string" || typeNode->str == "text" || typeNode->str == "combo") {
                entry.type = WebParameterType::String;
                if (defNode && defNode->kind == detail::MiniJson::Kind::String) entry.defaultText = defNode->str;
                entry.textValue = entry.defaultText;
            } else {
                continue;
            }

            const auto* minNode = item.Find("min");
            const auto* maxNode = item.Find("max");
            if (minNode && maxNode &&
                minNode->kind == detail::MiniJson::Kind::Number &&
                maxNode->kind == detail::MiniJson::Kind::Number &&
                maxNode->number >= minNode->number) {
                entry.hasRange = true;
                entry.minValue = minNode->number;
                entry.maxValue = maxNode->number;
            }
            if (const auto* stepNode = item.Find("step");
                stepNode && stepNode->kind == detail::MiniJson::Kind::Number && stepNode->number > 0.0) {
                entry.stepValue = stepNode->number;
            }
            detail::ClampEntryValue(entry);
            out->entries.push_back(std::move(entry));
        }
        return !out->entries.empty();
    }

    // Format 2: Wallpaper Engine project.json -> { "general": { "properties": { "<key>": { ... } } } }
    if (const auto* general = root.Find("general"); general && general->kind == detail::MiniJson::Kind::Object) {
        const auto* props = general->Find("properties");
        if (props && props->kind == detail::MiniJson::Kind::Object) {
            for (const auto& [key, prop] : props->obj) {
                if (key.empty() || prop.kind != detail::MiniJson::Kind::Object) continue;
                const auto* typeNode = prop.Find("type");
                if (!typeNode || typeNode->kind != detail::MiniJson::Kind::String) continue;

                WebParameterEntry entry;
                entry.id = key;
                entry.label = key;
                if (const auto* txt = prop.Find("text"); txt && txt->kind == detail::MiniJson::Kind::String && !txt->str.empty())
                    entry.label = txt->str;

                const auto* valNode = prop.Find("value");
                if (typeNode->str == "slider" || typeNode->str == "float") {
                    entry.type = WebParameterType::Float;
                    if (valNode && valNode->kind == detail::MiniJson::Kind::Number) entry.defaultNumber = valNode->number;
                    entry.numberValue = entry.defaultNumber;
                } else if (typeNode->str == "bool") {
                    entry.type = WebParameterType::Bool;
                    if (valNode && valNode->kind == detail::MiniJson::Kind::Bool) entry.defaultBool = valNode->boolean;
                    entry.boolValue = entry.defaultBool;
                } else if (typeNode->str == "color") {
                    entry.type = WebParameterType::Color;
                    if (valNode && valNode->kind == detail::MiniJson::Kind::String) entry.defaultText = valNode->str;
                    else entry.defaultText = "1 1 1";
                    entry.textValue = entry.defaultText;
                } else if (typeNode->str == "text" || typeNode->str == "combo" || typeNode->str == "string") {
                    entry.type = WebParameterType::String;
                    if (valNode && valNode->kind == detail::MiniJson::Kind::String) entry.defaultText = valNode->str;
                    entry.textValue = entry.defaultText;
                } else {
                    continue;
                }

                const auto* minNode = prop.Find("min");
                const auto* maxNode = prop.Find("max");
                if (minNode && maxNode &&
                    minNode->kind == detail::MiniJson::Kind::Number &&
                    maxNode->kind == detail::MiniJson::Kind::Number &&
                    maxNode->number >= minNode->number) {
                    entry.hasRange = true;
                    entry.minValue = minNode->number;
                    entry.maxValue = maxNode->number;
                }
                detail::ClampEntryValue(entry);
                out->entries.push_back(std::move(entry));
            }
            return !out->entries.empty();
        }
    }

    return false;
}

inline bool ApplyWebParameterOverrides(std::string_view overridesJsonUtf8, WebParameterDocument* doc) {
    if (!doc || overridesJsonUtf8.empty()) return false;
    detail::MiniJson root;
    detail::MiniJsonParser parser(overridesJsonUtf8);
    if (!parser.Parse(&root) || root.kind != detail::MiniJson::Kind::Object) return false;
    const auto* values = root.Find("values");
    if (!values || values->kind != detail::MiniJson::Kind::Object) return false;

    for (const auto& [key, val] : values->obj) {
        auto* entry = doc->Find(key);
        if (!entry) continue;
        if ((entry->type == WebParameterType::Float || entry->type == WebParameterType::Int) &&
            val.kind == detail::MiniJson::Kind::Number) {
            entry->numberValue = val.number;
            detail::ClampEntryValue(*entry);
        } else if (entry->type == WebParameterType::Bool && val.kind == detail::MiniJson::Kind::Bool) {
            entry->boolValue = val.boolean;
        } else if ((entry->type == WebParameterType::Color || entry->type == WebParameterType::String) &&
                   val.kind == detail::MiniJson::Kind::String) {
            entry->textValue = val.str;
        }
    }
    return true;
}

inline void ResetWebParametersToDefaults(WebParameterDocument* doc) noexcept {
    if (!doc) return;
    for (auto& e : doc->entries) {
        e.numberValue = e.defaultNumber;
        e.boolValue = e.defaultBool;
        e.textValue = e.defaultText;
        detail::ClampEntryValue(e);
    }
}

inline std::string SerializeWebParameterOverrides(const WebParameterDocument& doc) {
    std::string out = "{\"schema\":1,\"values\":{";
    for (std::size_t i = 0; i < doc.entries.size(); ++i) {
        if (i != 0) out += ',';
        const auto& e = doc.entries[i];
        out += "\"" + detail::EscapeJsonString(e.id) + "\":";
        switch (e.type) {
        case WebParameterType::Float:
            out += detail::FormatJsonNumber(e.numberValue);
            break;
        case WebParameterType::Int:
            out += std::to_string(static_cast<long long>(std::llround(e.numberValue)));
            break;
        case WebParameterType::Bool:
            out += e.boolValue ? "true" : "false";
            break;
        case WebParameterType::Color:
        case WebParameterType::String:
            out += "\"" + detail::EscapeJsonString(e.textValue) + "\"";
            break;
        }
    }
    out += "}}";
    return out;
}

// Emits the exact message envelope consumed by window.wallpaperPropertyListener.applyUserProperties.
inline std::string BuildWebPropertiesEnvelopeJson(const WebParameterDocument& doc) {
    std::string out = "{\"type\":\"properties\",\"properties\":{";
    for (std::size_t i = 0; i < doc.entries.size(); ++i) {
        if (i != 0) out += ',';
        const auto& e = doc.entries[i];
        out += "\"" + detail::EscapeJsonString(e.id) + "\":{\"value\":";
        switch (e.type) {
        case WebParameterType::Float:
            out += detail::FormatJsonNumber(e.numberValue);
            break;
        case WebParameterType::Int:
            out += std::to_string(static_cast<long long>(std::llround(e.numberValue)));
            break;
        case WebParameterType::Bool:
            out += e.boolValue ? "true" : "false";
            break;
        case WebParameterType::Color:
        case WebParameterType::String:
            out += "\"" + detail::EscapeJsonString(e.textValue) + "\"";
            break;
        }
        out += "}";
    }
    out += "}}";
    return out;
}

} // namespace whaledesk::wallpaper
