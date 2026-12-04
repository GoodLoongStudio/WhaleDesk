#pragma once

// WE-D3: Pure-logic HDR swap-chain negotiation policy, HLSL shader compile/device-reset
// safety guard, and bounded sandbox expression evaluator for controlled scripts.
// Zero Windows headers so it is verified in both Linux and MSVC pure-logic tests.

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>

namespace whaledesk::content {

// ---------------------------------------------------------------------------
// 1. HDR Output Negotiation Policy
// ---------------------------------------------------------------------------

enum class SwapChainColorProfile {
    SdrBgra8,       // DXGI_FORMAT_B8G8R8A8_UNORM + sRGB
    HdrScRgbFp16,   // DXGI_FORMAT_R16G16B16A16_FLOAT + G10_NONE_P709 (scRGB)
    Hdr10Rgb10A2,   // DXGI_FORMAT_R10G10B10A2_UNORM + G2084_NONE_P2020 (PQ)
};

struct HdrDisplayCapability {
    bool monitorSupportsHdr{false};
    float maxLuminanceNits{80.0f};
    float sdrWhiteLevelNits{80.0f};
};

inline SwapChainColorProfile NegotiateSwapChainColorProfile(
    bool hdrRequested,
    const HdrDisplayCapability& display,
    bool preferFp16 = true) noexcept {
    if (!hdrRequested || !display.monitorSupportsHdr) {
        return SwapChainColorProfile::SdrBgra8;
    }
    return preferFp16 ? SwapChainColorProfile::HdrScRgbFp16 : SwapChainColorProfile::Hdr10Rgb10A2;
}

inline float ComputeHdrLinearGain(const HdrDisplayCapability& display) noexcept {
    if (!display.monitorSupportsHdr || !std::isfinite(display.maxLuminanceNits)) return 1.0f;
    const float white = std::clamp(
        std::isfinite(display.sdrWhiteLevelNits) ? display.sdrWhiteLevelNits : 80.0f,
        80.0f, 480.0f);
    const float peak = std::clamp(display.maxLuminanceNits, white, 4000.0f);
    return std::clamp(peak / white, 1.0f, 12.0f);
}

// ---------------------------------------------------------------------------
// 2. Shader & Device-Reset Safety Isolation Guard
// ---------------------------------------------------------------------------

inline constexpr std::size_t kMaxCustomShaderBytes = 256u * 1024u;
inline constexpr std::uint32_t kMaxShaderLines = 4096u;
inline constexpr std::uint32_t kMaxDeviceRecoveryAttempts = 2u;

inline bool ValidateShaderSourceSafetyBudget(std::string_view hlslSource, std::wstring* error = nullptr) {
    if (hlslSource.empty()) {
        if (error) *error = L"Shader source is empty.";
        return false;
    }
    if (hlslSource.size() > kMaxCustomShaderBytes) {
        if (error) *error = L"Custom shader exceeds 256 KiB safety budget.";
        return false;
    }
    std::uint32_t lines = 1;
    for (char ch : hlslSource) {
        if (ch == '\0') {
            if (error) *error = L"Custom shader contains embedded NUL bytes.";
            return false;
        }
        if (ch == '\n' && ++lines > kMaxShaderLines) {
            if (error) *error = L"Custom shader exceeds 4096-line safety budget.";
            return false;
        }
    }
    // Reject obvious unbounded loop idioms before invoking D3DCompile.
    static constexpr std::string_view kForbiddenPatterns[] = {
        "while(true)", "while (true)", "while(1)", "while (1)", "for(;;)", "for (;;)", "for( ; ; )"
    };
    for (const auto pattern : kForbiddenPatterns) {
        if (hlslSource.find(pattern) != std::string_view::npos) {
            if (error) *error = L"Custom shader contains an unbounded loop construct rejected by the safety guard.";
            return false;
        }
    }
    return true;
}

class ShaderExecutionGuard {
public:
    bool IsIsolated() const noexcept { return isolated_; }
    std::uint32_t ConsecutiveFaults() const noexcept { return faults_; }
    std::uint32_t RecoveryAttempts() const noexcept { return recoveries_; }

    void RecordHealthyFrame() noexcept {
        faults_ = 0;
    }

    // Returns true if the caller may attempt recovery; false once the fault budget is
    // exhausted and the custom shader must be isolated to built-in fallback rendering.
    bool RecordFrameFault() noexcept {
        ++faults_;
        if (faults_ >= 3u) {
            if (recoveries_ < kMaxDeviceRecoveryAttempts) {
                ++recoveries_;
                faults_ = 0;
                return true;
            }
            isolated_ = true;
            return false;
        }
        return true;
    }

    bool RecordDeviceRemoved() noexcept {
        if (recoveries_ < kMaxDeviceRecoveryAttempts) {
            ++recoveries_;
            faults_ = 0;
            return true;
        }
        isolated_ = true;
        return false;
    }

    void ForceIsolate() noexcept { isolated_ = true; }
    void Reset() noexcept {
        isolated_ = false;
        faults_ = 0;
        recoveries_ = 0;
    }

private:
    bool isolated_{false};
    std::uint32_t faults_{0};
    std::uint32_t recoveries_{0};
};

// ---------------------------------------------------------------------------
// 3. Controlled Bounded Expression Evaluator (Sandbox Script Runtime)
// ---------------------------------------------------------------------------

struct ScriptEvalContext {
    double time{0.0};
    double deltaTime{0.0};
    double audio{0.0};
    double bass{0.0};
    double mid{0.0};
    double treble{0.0};
    double mouseX{0.5};
    double mouseY{0.5};
    std::array<double, 4> params{0.0, 0.0, 0.0, 0.0};
};

class SafeExpressionEvaluator {
public:
    static constexpr int kMaxDepth = 16;
    static constexpr int kMaxOps = 128;

    static bool Evaluate(std::string_view expr, const ScriptEvalContext& ctx, double* out) noexcept {
        if (!out || expr.empty() || expr.size() > 512u) return false;
        SafeExpressionEvaluator parser(expr, ctx);
        double value = 0.0;
        if (!parser.ParseAddSub(&value, 0)) return false;
        parser.SkipWs();
        if (parser.pos_ != parser.src_.size() || !std::isfinite(value)) return false;
        *out = value;
        return true;
    }

private:
    SafeExpressionEvaluator(std::string_view src, const ScriptEvalContext& ctx)
        : src_(src), ctx_(ctx) {}

    bool TickOp() noexcept { return ++ops_ <= kMaxOps; }

    void SkipWs() noexcept {
        while (pos_ < src_.size() && std::isspace(static_cast<unsigned char>(src_[pos_]))) ++pos_;
    }

    bool ParseAddSub(double* out, int depth) noexcept {
        if (depth > kMaxDepth || !TickOp()) return false;
        double lhs = 0.0;
        if (!ParseMulDiv(&lhs, depth + 1)) return false;
        while (true) {
            SkipWs();
            if (pos_ >= src_.size()) break;
            const char op = src_[pos_];
            if (op != '+' && op != '-') break;
            ++pos_;
            double rhs = 0.0;
            if (!ParseMulDiv(&rhs, depth + 1)) return false;
            lhs = (op == '+') ? (lhs + rhs) : (lhs - rhs);
            if (!std::isfinite(lhs)) return false;
        }
        *out = lhs;
        return true;
    }

    bool ParseMulDiv(double* out, int depth) noexcept {
        if (depth > kMaxDepth || !TickOp()) return false;
        double lhs = 0.0;
        if (!ParseUnary(&lhs, depth + 1)) return false;
        while (true) {
            SkipWs();
            if (pos_ >= src_.size()) break;
            const char op = src_[pos_];
            if (op != '*' && op != '/') break;
            ++pos_;
            double rhs = 0.0;
            if (!ParseUnary(&rhs, depth + 1)) return false;
            if (op == '*') {
                lhs *= rhs;
            } else {
                if (std::fabs(rhs) < 1e-9) return false;
                lhs /= rhs;
            }
            if (!std::isfinite(lhs)) return false;
        }
        *out = lhs;
        return true;
    }

    bool ParseUnary(double* out, int depth) noexcept {
        if (depth > kMaxDepth || !TickOp()) return false;
        SkipWs();
        if (pos_ < src_.size() && src_[pos_] == '-') {
            ++pos_;
            double v = 0.0;
            if (!ParseUnary(&v, depth + 1)) return false;
            *out = -v;
            return true;
        }
        if (pos_ < src_.size() && src_[pos_] == '+') {
            ++pos_;
            return ParseUnary(out, depth + 1);
        }
        return ParsePrimary(out, depth + 1);
    }

    bool ParsePrimary(double* out, int depth) noexcept {
        if (depth > kMaxDepth || !TickOp()) return false;
        SkipWs();
        if (pos_ >= src_.size()) return false;

        if (src_[pos_] == '(') {
            ++pos_;
            if (!ParseAddSub(out, depth + 1)) return false;
            SkipWs();
            if (pos_ >= src_.size() || src_[pos_] != ')') return false;
            ++pos_;
            return true;
        }

        if (std::isdigit(static_cast<unsigned char>(src_[pos_])) || src_[pos_] == '.') {
            return ParseNumber(out);
        }

        if (std::isalpha(static_cast<unsigned char>(src_[pos_])) || src_[pos_] == '_') {
            const std::size_t start = pos_;
            while (pos_ < src_.size() &&
                   (std::isalnum(static_cast<unsigned char>(src_[pos_])) || src_[pos_] == '_')) {
                ++pos_;
            }
            const std::string_view ident = src_.substr(start, pos_ - start);
            SkipWs();
            if (pos_ < src_.size() && src_[pos_] == '(') {
                return ParseFunctionCall(ident, out, depth + 1);
            }
            return ResolveVariable(ident, out);
        }
        return false;
    }

    bool ParseNumber(double* out) noexcept {
        const std::size_t start = pos_;
        bool seenDot = false;
        bool seenDigit = false;
        while (pos_ < src_.size()) {
            const char ch = src_[pos_];
            if (std::isdigit(static_cast<unsigned char>(ch))) {
                seenDigit = true;
                ++pos_;
            } else if (ch == '.' && !seenDot) {
                seenDot = true;
                ++pos_;
            } else {
                break;
            }
        }
        if (!seenDigit) return false;
        char* end = nullptr;
        const std::string tok(src_.substr(start, pos_ - start));
        const double val = std::strtod(tok.c_str(), &end);
        if (!end || *end != '\0' || !std::isfinite(val)) return false;
        *out = val;
        return true;
    }

    bool ResolveVariable(std::string_view id, double* out) const noexcept {
        if (id == "t" || id == "time") { *out = ctx_.time; return true; }
        if (id == "dt") { *out = ctx_.deltaTime; return true; }
        if (id == "audio") { *out = ctx_.audio; return true; }
        if (id == "bass") { *out = ctx_.bass; return true; }
        if (id == "mid") { *out = ctx_.mid; return true; }
        if (id == "treble") { *out = ctx_.treble; return true; }
        if (id == "mx") { *out = ctx_.mouseX; return true; }
        if (id == "my") { *out = ctx_.mouseY; return true; }
        if (id == "p0") { *out = ctx_.params[0]; return true; }
        if (id == "p1") { *out = ctx_.params[1]; return true; }
        if (id == "p2") { *out = ctx_.params[2]; return true; }
        if (id == "p3") { *out = ctx_.params[3]; return true; }
        if (id == "pi") { *out = 3.14159265358979323846; return true; }
        return false;
    }

    bool ParseFunctionCall(std::string_view fn, double* out, int depth) noexcept {
        if (depth > kMaxDepth || !TickOp()) return false;
        ++pos_; // skip '('
        double args[3]{};
        int count = 0;
        SkipWs();
        if (pos_ >= src_.size() || src_[pos_] == ')') return false;
        while (true) {
            if (count >= 3) return false;
            if (!ParseAddSub(&args[count++], depth + 1)) return false;
            SkipWs();
            if (pos_ < src_.size() && src_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (pos_ < src_.size() && src_[pos_] == ')') {
                ++pos_;
                break;
            }
            return false;
        }

        if (count == 1) {
            if (fn == "sin") { *out = std::sin(args[0]); return true; }
            if (fn == "cos") { *out = std::cos(args[0]); return true; }
            if (fn == "abs") { *out = std::fabs(args[0]); return true; }
            if (fn == "sqrt") { *out = args[0] >= 0.0 ? std::sqrt(args[0]) : 0.0; return true; }
            if (fn == "saturate") { *out = std::clamp(args[0], 0.0, 1.0); return true; }
            return false;
        }
        if (count == 2) {
            if (fn == "min") { *out = std::min(args[0], args[1]); return true; }
            if (fn == "max") { *out = std::max(args[0], args[1]); return true; }
            return false;
        }
        if (count == 3) {
            if (fn == "clamp") {
                const double lo = std::min(args[1], args[2]);
                const double hi = std::max(args[1], args[2]);
                *out = std::clamp(args[0], lo, hi);
                return true;
            }
            if (fn == "lerp") {
                *out = args[0] + (args[1] - args[0]) * args[2];
                return true;
            }
            if (fn == "smoothstep") {
                const double denom = args[1] - args[0];
                if (std::fabs(denom) < 1e-9) { *out = 0.0; return true; }
                const double u = std::clamp((args[2] - args[0]) / denom, 0.0, 1.0);
                *out = u * u * (3.0 - 2.0 * u);
                return true;
            }
        }
        return false;
    }

    std::string_view src_;
    const ScriptEvalContext& ctx_;
    std::size_t pos_{0};
    int ops_{0};
};

} // namespace whaledesk::content
