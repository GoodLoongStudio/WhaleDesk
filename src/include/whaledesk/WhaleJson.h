#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace whaledesk::json {

struct JsonValue {
    enum class Type { Null, Bool, Number, String, Array, Object };

    Type type{Type::Null};
    bool boolVal{false};
    double numVal{0.0};
    std::string strVal;
    std::vector<JsonValue> arrVal;
    std::map<std::string, JsonValue> objVal;

    const JsonValue* Find(std::string_view key) const noexcept {
        if (type != Type::Object) return nullptr;
        const auto it = objVal.find(std::string(key));
        return it == objVal.end() ? nullptr : &it->second;
    }

    std::string GetString(std::string_view key, std::string_view fallback = {}) const {
        const auto* v = Find(key);
        if (!v || v->type != Type::String) return std::string(fallback);
        return v->strVal;
    }

    bool GetBool(std::string_view key, bool fallback = false) const noexcept {
        const auto* v = Find(key);
        if (!v || v->type != Type::Bool) return fallback;
        return v->boolVal;
    }

    double GetNumber(std::string_view key, double fallback = 0.0) const noexcept {
        const auto* v = Find(key);
        if (!v || v->type != Type::Number) return fallback;
        return v->numVal;
    }

    int GetInt(std::string_view key, int fallback = 0) const noexcept {
        const auto* v = Find(key);
        if (!v || v->type != Type::Number) return fallback;
        return static_cast<int>(std::llround(v->numVal));
    }
};

namespace detail {

inline void AppendUtf8Codepoint(std::string& out, unsigned cp) {
    if (cp <= 0x7Fu) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0x10FFFFu) {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

class Utf8Parser {
public:
    explicit Utf8Parser(std::string_view src) noexcept : src_(src) {}

    bool Parse(JsonValue& out) {
        SkipWs();
        if (!ParseValue(out, 0)) return false;
        SkipWs();
        return pos_ == src_.size();
    }

private:
    static constexpr int kMaxDepth = 64;

    void SkipWs() noexcept {
        while (pos_ < src_.size()) {
            const char c = src_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++pos_;
            } else {
                break;
            }
        }
    }

    bool Consume(char ch) noexcept {
        if (pos_ < src_.size() && src_[pos_] == ch) {
            ++pos_;
            return true;
        }
        return false;
    }

    bool MatchLiteral(std::string_view lit) noexcept {
        if (src_.substr(pos_, lit.size()) == lit) {
            pos_ += lit.size();
            return true;
        }
        return false;
    }

    static bool HexDigit(char c, unsigned& out) noexcept {
        if (c >= '0' && c <= '9') { out = static_cast<unsigned>(c - '0'); return true; }
        if (c >= 'a' && c <= 'f') { out = static_cast<unsigned>(c - 'a' + 10); return true; }
        if (c >= 'A' && c <= 'F') { out = static_cast<unsigned>(c - 'A' + 10); return true; }
        return false;
    }

    bool ReadHex4(unsigned& out) noexcept {
        if (pos_ + 4 > src_.size()) return false;
        unsigned cp = 0;
        for (int i = 0; i < 4; ++i) {
            unsigned d = 0;
            if (!HexDigit(src_[pos_++], d)) return false;
            cp = (cp << 4) | d;
        }
        out = cp;
        return true;
    }

    bool ParseString(std::string& out) {
        if (!Consume('"')) return false;
        out.clear();
        while (pos_ < src_.size()) {
            const unsigned char ch = static_cast<unsigned char>(src_[pos_++]);
            if (ch == '"') return true;
            if (ch < 0x20u) return false;
            if (ch == '\\') {
                if (pos_ >= src_.size()) return false;
                const char esc = src_[pos_++];
                switch (esc) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    unsigned cp = 0;
                    if (!ReadHex4(cp)) return false;
                    if (cp >= 0xD800u && cp <= 0xDBFFu &&
                        pos_ + 2 <= src_.size() && src_[pos_] == '\\' && src_[pos_ + 1] == 'u') {
                        const std::size_t saved = pos_;
                        pos_ += 2;
                        unsigned low = 0;
                        if (ReadHex4(low) && low >= 0xDC00u && low <= 0xDFFFu) {
                            cp = 0x10000u + ((cp - 0xD800u) << 10) + (low - 0xDC00u);
                        } else {
                            pos_ = saved;
                        }
                    }
                    AppendUtf8Codepoint(out, cp);
                    break;
                }
                default: return false;
                }
            } else {
                out.push_back(static_cast<char>(ch));
            }
        }
        return false;
    }

    bool ParseNumber(double& out) {
        const std::size_t start = pos_;
        if (pos_ < src_.size() && src_[pos_] == '-') ++pos_;
        if (pos_ >= src_.size() || src_[pos_] < '0' || src_[pos_] > '9') return false;
        if (src_[pos_] == '0') {
            ++pos_;
        } else {
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        }
        if (pos_ < src_.size() && src_[pos_] == '.') {
            ++pos_;
            if (pos_ >= src_.size() || src_[pos_] < '0' || src_[pos_] > '9') return false;
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        }
        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) ++pos_;
            if (pos_ >= src_.size() || src_[pos_] < '0' || src_[pos_] > '9') return false;
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        }
        const std::string token(src_.substr(start, pos_ - start));
        char* end = nullptr;
        out = std::strtod(token.c_str(), &end);
        return end == token.c_str() + token.size() && std::isfinite(out);
    }

    bool ParseArray(JsonValue& out, int depth) {
        if (depth >= kMaxDepth || !Consume('[')) return false;
        out.type = JsonValue::Type::Array;
        SkipWs();
        if (Consume(']')) return true;
        for (;;) {
            SkipWs();
            JsonValue elem;
            if (!ParseValue(elem, depth + 1)) return false;
            out.arrVal.push_back(std::move(elem));
            SkipWs();
            if (Consume(']')) return true;
            if (!Consume(',')) return false;
        }
    }

    bool ParseObject(JsonValue& out, int depth) {
        if (depth >= kMaxDepth || !Consume('{')) return false;
        out.type = JsonValue::Type::Object;
        SkipWs();
        if (Consume('}')) return true;
        for (;;) {
            SkipWs();
            std::string key;
            if (!ParseString(key)) return false;
            SkipWs();
            if (!Consume(':')) return false;
            SkipWs();
            JsonValue val;
            if (!ParseValue(val, depth + 1)) return false;
            out.objVal[std::move(key)] = std::move(val);
            SkipWs();
            if (Consume('}')) return true;
            if (!Consume(',')) return false;
        }
    }

    bool ParseValue(JsonValue& out, int depth) {
        if (depth >= kMaxDepth || pos_ >= src_.size()) return false;
        const char ch = src_[pos_];
        if (ch == '{') return ParseObject(out, depth);
        if (ch == '[') return ParseArray(out, depth);
        if (ch == '"') {
            out.type = JsonValue::Type::String;
            return ParseString(out.strVal);
        }
        if (ch == '-' || (ch >= '0' && ch <= '9')) {
            out.type = JsonValue::Type::Number;
            return ParseNumber(out.numVal);
        }
        if (MatchLiteral("true")) { out.type = JsonValue::Type::Bool; out.boolVal = true; return true; }
        if (MatchLiteral("false")) { out.type = JsonValue::Type::Bool; out.boolVal = false; return true; }
        if (MatchLiteral("null")) { out.type = JsonValue::Type::Null; return true; }
        return false;
    }

    std::string_view src_;
    std::size_t pos_{0};
};

} // namespace detail

inline bool ParseJsonUtf8(std::string_view src, JsonValue& out) {
    out = JsonValue{};
    return detail::Utf8Parser(src).Parse(out);
}

inline std::string EscapeJsonUtf8(std::string_view value) {
    std::string out;
    out.reserve(value.size() + 16);
    for (unsigned char ch : value) {
        switch (ch) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (ch < 0x20u) {
                char buf[7]{};
                std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(ch));
                out += buf;
            } else {
                out.push_back(static_cast<char>(ch));
            }
            break;
        }
    }
    return out;
}

} // namespace whaledesk::json
