#include "WallpaperControlCenterWebUi.h"

#include "../settings/DesktopAiProfileStore.h"
#include "whaledesk/ApiProfileNotifications.h"
#include "whaledesk/ApiUrlSecretPolicy.h"
#include "whaledesk/AppPaths.h"
#include "whaledesk/ContentSkillShare.h"
#include "whaledesk/L3Agent.h"
#include "whaledesk/NativeWindowTheme.h"
#include "whaledesk/RuntimeLogger.h"
#include "whaledesk/UnicodeProfileFile.h"
#include "whaledesk/WallpaperMonitorLayout.h"
#include "whaledesk/MonitorIdentifyOverlay.h"
#include "whaledesk/WindowsBackgroundCompat.h"
#include "whaledesk/WallpaperSafeMode.h"
#include "whaledesk/ConfigBackupManager.h"
#include "whaledesk/WindowsWallpaperSync.h"
#include "whaledesk/WallpaperPerformancePolicy.h"
#include "whaledesk/WallpaperRuntimeControl.h"
#include "whaledesk/WallpaperScaling.h"
#include "whaledesk/WhaleAudioDuckingPolicy.h"
#include "whaledesk/WhaleContentArchive.h"
#include "whaledesk/WhaleExternalContentMounts.h"
#include "whaledesk/WhaleLogPolicy.h"
#include "whaledesk/WhaleUtf8.h"
#ifdef WHALEDESK_HAS_GENERATED_VERSION
#include "WhaleDesKVersionGenerated.h"
#endif
#ifndef WHALEDESK_VERSION_WSTR
#define WHALEDESK_VERSION_WSTR L"0.1.3"
#endif

#include <WebView2.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wrl.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <locale>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace whaledesk::wallpaper {
namespace {

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

constexpr wchar_t kWebHostClass[] = L"WhaleDesK.ControlCenter.WebHost";
constexpr wchar_t kUiOrigin[] = L"https://whaledesk.ui/";
constexpr wchar_t kUiEntryUrl[] = L"https://whaledesk.ui/index.html";
constexpr UINT_PTR kIdleReleaseTimerId = 0x5744;
constexpr UINT kIdleReleaseDelayMs = 45000;
constexpr UINT_PTR kRevealFallbackTimerId = 0x5745;
constexpr UINT kRevealFallbackDelayMs = 750;
constexpr UINT kAsyncReplyMessage = WM_APP + 0x240;
constexpr UINT kDeferredActionMessage = WM_APP + 0x241;
constexpr wchar_t kStoredKeyMask[] = L"************************";

struct JsonValue {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type{Type::Null};
    bool boolVal{};
    double numVal{};
    std::wstring strVal;
    std::vector<JsonValue> arrVal;
    std::map<std::wstring, JsonValue> objVal;

    const JsonValue* Find(const std::wstring& key) const noexcept {
        if (type != Type::Object) return nullptr;
        const auto it = objVal.find(key);
        return it == objVal.end() ? nullptr : &it->second;
    }
    std::wstring GetString(const std::wstring& key, const std::wstring& fallback = {}) const {
        const auto* v = Find(key);
        if (!v || v->type != Type::String) return fallback;
        return v->strVal;
    }
    double GetNumber(const std::wstring& key, double fallback = 0.0) const noexcept {
        const auto* v = Find(key);
        if (!v || v->type != Type::Number) return fallback;
        return v->numVal;
    }
    int GetInt(const std::wstring& key, int fallback = 0) const noexcept {
        const auto* v = Find(key);
        if (!v || v->type != Type::Number) return fallback;
        return static_cast<int>(std::llround(v->numVal));
    }
    bool GetBool(const std::wstring& key, bool fallback = false) const noexcept {
        const auto* v = Find(key);
        if (!v || v->type != Type::Bool) return fallback;
        return v->boolVal;
    }
};

class JsonParser {
public:
    explicit JsonParser(std::wstring_view src) : src_(src) {}
    bool Parse(JsonValue& out) {
        SkipWs();
        if (!ParseValue(out)) return false;
        SkipWs();
        return pos_ == src_.size();
    }

private:
    void SkipWs() noexcept {
        while (pos_ < src_.size() &&
               (src_[pos_] == L' ' || src_[pos_] == L'\t' || src_[pos_] == L'\r' || src_[pos_] == L'\n')) {
            ++pos_;
        }
    }
    bool Consume(wchar_t ch) noexcept {
        if (pos_ < src_.size() && src_[pos_] == ch) { ++pos_; return true; }
        return false;
    }
    bool MatchLiteral(std::wstring_view lit) noexcept {
        if (src_.substr(pos_, lit.size()) == lit) { pos_ += lit.size(); return true; }
        return false;
    }
    static bool HexDigit(wchar_t c, unsigned& out) noexcept {
        if (c >= L'0' && c <= L'9') { out = static_cast<unsigned>(c - L'0'); return true; }
        if (c >= L'a' && c <= L'f') { out = static_cast<unsigned>(c - L'a' + 10); return true; }
        if (c >= L'A' && c <= L'F') { out = static_cast<unsigned>(c - L'A' + 10); return true; }
        return false;
    }
    bool ParseString(std::wstring& out) {
        if (!Consume(L'"')) return false;
        out.clear();
        while (pos_ < src_.size()) {
            const wchar_t ch = src_[pos_++];
            if (ch == L'"') return true;
            if (ch == L'\\') {
                if (pos_ >= src_.size()) return false;
                const wchar_t esc = src_[pos_++];
                switch (esc) {
                case L'"': out.push_back(L'"'); break;
                case L'\\': out.push_back(L'\\'); break;
                case L'/': out.push_back(L'/'); break;
                case L'b': out.push_back(L'\b'); break;
                case L'f': out.push_back(L'\f'); break;
                case L'n': out.push_back(L'\n'); break;
                case L'r': out.push_back(L'\r'); break;
                case L't': out.push_back(L'\t'); break;
                case L'u': {
                    if (pos_ + 4 > src_.size()) return false;
                    unsigned code = 0;
                    for (int i = 0; i < 4; ++i) {
                        unsigned d = 0;
                        if (!HexDigit(src_[pos_++], d)) return false;
                        code = (code << 4) | d;
                    }
                    out.push_back(static_cast<wchar_t>(code));
                    break;
                }
                default: return false;
                }
            } else {
                out.push_back(ch);
            }
        }
        return false;
    }
    bool ParseNumber(double& out) {
        const std::size_t start = pos_;
        if (pos_ < src_.size() && src_[pos_] == L'-') ++pos_;
        if (pos_ >= src_.size()) return false;
        while (pos_ < src_.size() && src_[pos_] >= L'0' && src_[pos_] <= L'9') ++pos_;
        if (pos_ < src_.size() && src_[pos_] == L'.') {
            ++pos_;
            while (pos_ < src_.size() && src_[pos_] >= L'0' && src_[pos_] <= L'9') ++pos_;
        }
        if (pos_ < src_.size() && (src_[pos_] == L'e' || src_[pos_] == L'E')) {
            ++pos_;
            if (pos_ < src_.size() && (src_[pos_] == L'+' || src_[pos_] == L'-')) ++pos_;
            while (pos_ < src_.size() && src_[pos_] >= L'0' && src_[pos_] <= L'9') ++pos_;
        }
        if (pos_ == start) return false;
        const std::wstring token(src_.substr(start, pos_ - start));
        wchar_t* end = nullptr;
        out = std::wcstod(token.c_str(), &end);
        return end != token.c_str();
    }
    bool ParseArray(JsonValue& out) {
        if (!Consume(L'[')) return false;
        out.type = JsonValue::Type::Array;
        SkipWs();
        if (Consume(L']')) return true;
        for (;;) {
            SkipWs();
            JsonValue elem;
            if (!ParseValue(elem)) return false;
            out.arrVal.push_back(std::move(elem));
            SkipWs();
            if (Consume(L']')) return true;
            if (!Consume(L',')) return false;
        }
    }
    bool ParseObject(JsonValue& out) {
        if (!Consume(L'{')) return false;
        out.type = JsonValue::Type::Object;
        SkipWs();
        if (Consume(L'}')) return true;
        for (;;) {
            SkipWs();
            std::wstring key;
            if (!ParseString(key)) return false;
            SkipWs();
            if (!Consume(L':')) return false;
            SkipWs();
            JsonValue val;
            if (!ParseValue(val)) return false;
            out.objVal[std::move(key)] = std::move(val);
            SkipWs();
            if (Consume(L'}')) return true;
            if (!Consume(L',')) return false;
        }
    }
    bool ParseValue(JsonValue& out) {
        if (pos_ >= src_.size()) return false;
        const wchar_t ch = src_[pos_];
        if (ch == L'{') return ParseObject(out);
        if (ch == L'[') return ParseArray(out);
        if (ch == L'"') { out.type = JsonValue::Type::String; return ParseString(out.strVal); }
        if (ch == L'-' || (ch >= L'0' && ch <= L'9')) { out.type = JsonValue::Type::Number; return ParseNumber(out.numVal); }
        if (MatchLiteral(L"true")) { out.type = JsonValue::Type::Bool; out.boolVal = true; return true; }
        if (MatchLiteral(L"false")) { out.type = JsonValue::Type::Bool; out.boolVal = false; return true; }
        if (MatchLiteral(L"null")) { out.type = JsonValue::Type::Null; return true; }
        return false;
    }

    std::wstring_view src_;
    std::size_t pos_{};
};

std::wstring JsonEscapeString(std::wstring_view value) {
    std::wstring out;
    out.reserve(value.size() + 8);
    out.push_back(L'"');
    for (wchar_t ch : value) {
        switch (ch) {
        case L'"': out += L"\\\""; break;
        case L'\\': out += L"\\\\"; break;
        case L'\b': out += L"\\b"; break;
        case L'\f': out += L"\\f"; break;
        case L'\n': out += L"\\n"; break;
        case L'\r': out += L"\\r"; break;
        case L'\t': out += L"\\t"; break;
        default:
            if (static_cast<unsigned int>(ch) < 0x20u) {
                wchar_t buf[8]{};
                swprintf_s(buf, L"\\u%04x", static_cast<unsigned int>(ch));
                out += buf;
            } else {
                out.push_back(ch);
            }
            break;
        }
    }
    out.push_back(L'"');
    return out;
}

std::wstring JsonResponse(int id, bool ok, const std::wstring& dataJsonOrError) {
    std::wstring out = L"{\"type\":\"response\",\"id\":";
    out += std::to_wstring(id);
    out += ok ? L",\"ok\":true,\"data\":" : L",\"ok\":false,\"error\":";
    out += ok ? (dataJsonOrError.empty() ? L"{}" : dataJsonOrError) : JsonEscapeString(dataJsonOrError);
    out.push_back(L'}');
    return out;
}

std::wstring JsonEvent(const wchar_t* name, const std::wstring& dataJson) {
    std::wstring out = L"{\"type\":\"event\",\"name\":";
    out += JsonEscapeString(name);
    out += L",\"data\":";
    out += dataJson.empty() ? L"{}" : dataJson;
    out.push_back(L'}');
    return out;
}

std::wstring Utf8ToWide(std::string_view utf8) {
    return whaledesk::utf8::Utf8ToWide(utf8);
}

std::wstring ReadTextFileUtf8(const fs::path& path, std::size_t maxBytes = 512 * 1024) {
    std::error_code ec;
    if (path.empty() || !fs::is_regular_file(path, ec)) return {};
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    std::string bytes;
    bytes.resize(std::min<std::size_t>(maxBytes, static_cast<std::size_t>(fs::file_size(path, ec))));
    if (!bytes.empty()) in.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return Utf8ToWide(bytes);
}

std::wstring ReadLogTailJson(std::size_t maxLines = 300) {
    const fs::path logPath = whaledesk::RuntimeLogPath(L"desktop-debug.log");
    std::vector<std::wstring> lines;
    std::error_code ec;
    if (!logPath.empty() && fs::is_regular_file(logPath, ec)) {
        const std::uintmax_t fileSize = fs::file_size(logPath, ec);
        constexpr std::uintmax_t kTailBytes = 128 * 1024;
        std::ifstream in(logPath, std::ios::binary);
        if (in) {
            if (fileSize > kTailBytes) {
                in.seekg(static_cast<std::streamoff>(fileSize - kTailBytes));
            }
            std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            std::wstring text = Utf8ToWide(raw);
            std::size_t start = 0;
            if (fileSize > kTailBytes) {
                const std::size_t nl = text.find(L'\n');
                if (nl != std::wstring::npos) start = nl + 1;
            }
            while (start < text.size()) {
                std::size_t end = text.find(L'\n', start);
                if (end == std::wstring::npos) end = text.size();
                std::wstring line = text.substr(start, end - start);
                while (!line.empty() && (line.back() == L'\r' || line.back() == L'\n')) line.pop_back();
                if (!line.empty()) lines.push_back(std::move(line));
                start = end + 1;
            }
            if (lines.size() > maxLines) {
                lines.erase(lines.begin(), lines.begin() + static_cast<std::ptrdiff_t>(lines.size() - maxLines));
            }
        }
    }
    std::wstring json = L"{\"path\":";
    json += JsonEscapeString(logPath.wstring());
    json += L",\"lines\":[";
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (i > 0) json.push_back(L',');
        json += JsonEscapeString(lines[i]);
    }
    json += L"]}";
    return json;
}

fs::path WallpaperIniPath() {
    const fs::path dir = paths::EnsureStateRoot();
    return dir.empty() ? fs::path{} : dir / L"wallpaper.ini";
}

std::wstring ReadIniText(const fs::path& path, const wchar_t* section, const wchar_t* key, const wchar_t* fallback) {
    wchar_t buf[256]{};
    GetPrivateProfileStringW(section, key, fallback, buf, 256, path.c_str());
    return buf;
}

constexpr wchar_t kAutoStartRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kAutoStartRunValue[] = L"WhaleDesK";

bool IsPackagedProcess() noexcept {
    using GetCurrentPackageFullNameFn = LONG(WINAPI*)(UINT32*, PWSTR);
    const HMODULE kernel32 = GetModuleHandleW(L"kernel32.dll");
    if (!kernel32) return false;
    const auto fn = reinterpret_cast<GetCurrentPackageFullNameFn>(
        GetProcAddress(kernel32, "GetCurrentPackageFullName"));
    if (!fn) return false;
    UINT32 length = 0;
    return fn(&length, nullptr) == ERROR_INSUFFICIENT_BUFFER;
}

bool IsUnpackagedAutoStartEnabled() noexcept {
    wchar_t buffer[1024]{};
    DWORD bytes = sizeof(buffer);
    DWORD type = 0;
    const LONG rc = RegGetValueW(
        HKEY_CURRENT_USER, kAutoStartRunKey, kAutoStartRunValue,
        RRF_RT_REG_SZ, &type, buffer, &bytes);
    return rc == ERROR_SUCCESS && buffer[0] != L'\0';
}

bool SetUnpackagedAutoStartEnabled(bool enabled, std::wstring* error) {
    if (!enabled) {
        const LONG rc = RegDeleteKeyValueW(HKEY_CURRENT_USER, kAutoStartRunKey, kAutoStartRunValue);
        if (rc == ERROR_SUCCESS || rc == ERROR_FILE_NOT_FOUND) return true;
        if (error) *error = L"无法移除开机启动项，Win32=" + std::to_wstring(rc);
        return false;
    }
    const fs::path exe = paths::ExecutableDirectory() / L"WhaleDesK.exe";
    std::error_code ec;
    if (!fs::is_regular_file(exe, ec) || ec) {
        if (error) *error = L"未找到主程序 WhaleDesK.exe。";
        return false;
    }
    HKEY key = nullptr;
    const LONG opened = RegCreateKeyExW(
        HKEY_CURRENT_USER, kAutoStartRunKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr);
    if (opened != ERROR_SUCCESS) {
        if (error) *error = L"无法打开开机启动注册表项，Win32=" + std::to_wstring(opened);
        return false;
    }
    const std::wstring cmd = L"\"" + exe.wstring() + L"\" --startup";
    const LONG written = RegSetValueExW(
        key, kAutoStartRunValue, 0, REG_SZ,
        reinterpret_cast<const BYTE*>(cmd.c_str()),
        static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
    if (written == ERROR_SUCCESS) return true;
    if (error) *error = L"无法写入开机启动项，Win32=" + std::to_wstring(written);
    return false;
}

bool IsValidControlCenterTabKey(std::wstring_view tab) noexcept {
    return tab == L"wallpapers" || tab == L"widgets" || tab == L"performance" ||
           tab == L"ai" || tab == L"skills" || tab == L"logs" || tab == L"about";
}

std::wstring ReadPerformanceJson() {
    const fs::path path = WallpaperIniPath();
    if (path.empty()) return L"{}";
    text::ScopedProfileFileLock lock(path);
    text::EnsureUtf16LeProfileFile(path, nullptr);
    text::FlushProfileCache(path);

    auto readFloat = [&](const wchar_t* key, float fallback) -> float {
        const std::wstring s = ReadIniText(path, L"Wallpaper", key, L"");
        if (s.empty()) return fallback;
        wchar_t* end = nullptr;
        const float v = std::wcstof(s.c_str(), &end);
        return end == s.c_str() ? fallback : v;
    };

    const int fpsCap = NormalizeFpsCap(static_cast<int>(GetPrivateProfileIntW(L"Wallpaper", L"FpsCap", 30, path.c_str())));
    const int throttleFps = NormalizeFpsCap(static_cast<int>(GetPrivateProfileIntW(L"Wallpaper", L"ThrottleFps", 15, path.c_str())));
    const int idleSeconds = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Wallpaper", L"IdleThresholdSeconds", 120, path.c_str())), 30, 3600);
    const bool perMonitor = GetPrivateProfileIntW(L"Wallpaper", L"PerMonitorPolicy", 1, path.c_str()) != 0;
    const bool videoLoop = GetPrivateProfileIntW(L"Wallpaper", L"VideoLoop", 1, path.c_str()) != 0;
    const bool videoMuted = GetPrivateProfileIntW(L"Wallpaper", L"VideoMuted", 1, path.c_str()) != 0;
    const float videoVolume = std::clamp(readFloat(L"VideoVolume", 0.0f), 0.0f, 1.0f);
    const float videoRate = std::clamp(readFloat(L"VideoRate", 1.0f), 0.25f, 4.0f);
    const float focalX = ClampFocal(readFloat(L"FocalX", 0.5f));
    const float focalY = ClampFocal(readFloat(L"FocalY", 0.5f));
    const bool syncAccent = GetPrivateProfileIntW(L"Ecosystem", L"SyncWindowsAccent", 0, path.c_str()) != 0;
    const bool syncWallpaper = GetPrivateProfileIntW(L"Ecosystem", L"SyncWindowsWallpaper", 0, path.c_str()) != 0;

    std::wostringstream ss;
    ss.imbue(std::locale::classic());
    ss << L"{\"fpsCap\":" << fpsCap
       << L",\"throttleFps\":" << throttleFps
       << L",\"idleThresholdSeconds\":" << idleSeconds
       << L",\"perMonitorPolicy\":" << (perMonitor ? L"true" : L"false")
       << L",\"videoLoop\":" << (videoLoop ? L"true" : L"false")
       << L",\"videoMuted\":" << (videoMuted ? L"true" : L"false")
       << L",\"videoVolume\":" << videoVolume
       << L",\"videoRate\":" << videoRate
       << L",\"focalX\":" << focalX
       << L",\"focalY\":" << focalY
       << L",\"syncWindowsAccent\":" << (syncAccent ? L"true" : L"false")
       << L",\"syncWindowsWallpaper\":" << (syncWallpaper ? L"true" : L"false")
       << L",\"layout\":" << JsonEscapeString(LayoutModeKey(ParseLayoutMode(ReadIniText(path, L"Wallpaper", L"Layout", L"span"))))
       << L",\"scale\":" << JsonEscapeString(ScaleModeKey(ParseScaleMode(ReadIniText(path, L"Wallpaper", L"Scale", L"cover"))))
       << L",\"fullscreenAction\":" << JsonEscapeString(PerformanceActionKey(ParsePerformanceAction(ReadIniText(path, L"Wallpaper", L"FullscreenAction", L"pause"))))
       << L",\"maximizedAction\":" << JsonEscapeString(PerformanceActionKey(ParsePerformanceAction(ReadIniText(path, L"Wallpaper", L"MaximizedAction", L"throttle"))))
       << L",\"focusedAction\":" << JsonEscapeString(PerformanceActionKey(ParsePerformanceAction(ReadIniText(path, L"Wallpaper", L"FocusedAction", L"normal"))))
       << L",\"gameRunningAction\":" << JsonEscapeString(PerformanceActionKey(ParsePerformanceAction(ReadIniText(path, L"Wallpaper", L"GameRunningAction", L"pause"))))
       << L",\"remoteSessionAction\":" << JsonEscapeString(PerformanceActionKey(ParsePerformanceAction(ReadIniText(path, L"Wallpaper", L"RemoteSessionAction", L"throttle"))))
       << L",\"batterySaverAction\":" << JsonEscapeString(PerformanceActionKey(ParsePerformanceAction(ReadIniText(path, L"Wallpaper", L"BatterySaverAction", L"throttle"))))
       << L",\"lockedSessionAction\":" << JsonEscapeString(PerformanceActionKey(ParsePerformanceAction(ReadIniText(path, L"Wallpaper", L"LockedSessionAction", L"stop"))))
       << L",\"idleAction\":" << JsonEscapeString(PerformanceActionKey(ParsePerformanceAction(ReadIniText(path, L"Wallpaper", L"IdleAction", L"throttle"))))
       << L",\"otherAppAudioAction\":" << JsonEscapeString(OtherAppAudioActionKey(ParseOtherAppAudioAction(ReadIniText(path, L"Wallpaper", L"OtherAppAudioAction", L"mute"))))
       << L",\"packagedStartup\":" << (IsPackagedProcess() ? L"true" : L"false")
       << L",\"autoStart\":" << ((!IsPackagedProcess() && IsUnpackagedAutoStartEnabled()) ? L"true" : L"false")
       << L"}";
    return ss.str();
}

void SavePerformanceFromJson(const JsonValue& msg) {
    const fs::path path = WallpaperIniPath();
    if (path.empty()) return;
    {
        text::ScopedProfileFileLock lock(path);
        text::EnsureUtf16LeProfileFile(path, nullptr);
        text::FlushProfileCache(path);

        auto writeStr = [&](const wchar_t* sec, const wchar_t* key, const std::wstring& val) {
            WritePrivateProfileStringW(sec, key, val.c_str(), path.c_str());
        };
        auto writeFloat = [&](const wchar_t* key, float val) {
            wchar_t buf[32]{};
            swprintf_s(buf, L"%.3f", val);
            writeStr(L"Wallpaper", key, buf);
        };

        if (msg.Find(L"fpsCap")) writeStr(L"Wallpaper", L"FpsCap", std::to_wstring(NormalizeFpsCap(msg.GetInt(L"fpsCap", 30))));
        if (msg.Find(L"throttleFps")) writeStr(L"Wallpaper", L"ThrottleFps", std::to_wstring(NormalizeFpsCap(msg.GetInt(L"throttleFps", 15))));
        if (msg.Find(L"idleThresholdSeconds")) {
            writeStr(L"Wallpaper", L"IdleThresholdSeconds", std::to_wstring(std::clamp(msg.GetInt(L"idleThresholdSeconds", 120), 30, 3600)));
        }
        if (msg.Find(L"perMonitorPolicy")) writeStr(L"Wallpaper", L"PerMonitorPolicy", msg.GetBool(L"perMonitorPolicy", true) ? L"1" : L"0");
        if (msg.Find(L"layout")) writeStr(L"Wallpaper", L"Layout", LayoutModeKey(ParseLayoutMode(msg.GetString(L"layout", L"span"))));
        if (msg.Find(L"scale")) writeStr(L"Wallpaper", L"Scale", ScaleModeKey(ParseScaleMode(msg.GetString(L"scale", L"cover"))));
        if (msg.Find(L"focalX")) writeFloat(L"FocalX", ClampFocal(static_cast<float>(msg.GetNumber(L"focalX", 0.5))));
        if (msg.Find(L"focalY")) writeFloat(L"FocalY", ClampFocal(static_cast<float>(msg.GetNumber(L"focalY", 0.5))));
        if (msg.Find(L"fullscreenAction")) {
            const auto action = ParsePerformanceAction(msg.GetString(L"fullscreenAction", L"pause"));
            writeStr(L"Wallpaper", L"FullscreenAction", PerformanceActionKey(action));
            writeStr(L"Wallpaper", L"PauseFullscreen", action == PerformanceAction::Pause ? L"1" : L"0");
        }
        if (msg.Find(L"maximizedAction")) writeStr(L"Wallpaper", L"MaximizedAction", PerformanceActionKey(ParsePerformanceAction(msg.GetString(L"maximizedAction", L"throttle"))));
        if (msg.Find(L"focusedAction")) writeStr(L"Wallpaper", L"FocusedAction", PerformanceActionKey(ParsePerformanceAction(msg.GetString(L"focusedAction", L"normal"))));
        if (msg.Find(L"gameRunningAction")) writeStr(L"Wallpaper", L"GameRunningAction", PerformanceActionKey(ParsePerformanceAction(msg.GetString(L"gameRunningAction", L"pause"))));
        if (msg.Find(L"remoteSessionAction")) writeStr(L"Wallpaper", L"RemoteSessionAction", PerformanceActionKey(ParsePerformanceAction(msg.GetString(L"remoteSessionAction", L"throttle"))));
        if (msg.Find(L"batterySaverAction")) writeStr(L"Wallpaper", L"BatterySaverAction", PerformanceActionKey(ParsePerformanceAction(msg.GetString(L"batterySaverAction", L"throttle"))));
        if (msg.Find(L"lockedSessionAction")) writeStr(L"Wallpaper", L"LockedSessionAction", PerformanceActionKey(ParsePerformanceAction(msg.GetString(L"lockedSessionAction", L"stop"))));
        if (msg.Find(L"idleAction")) writeStr(L"Wallpaper", L"IdleAction", PerformanceActionKey(ParsePerformanceAction(msg.GetString(L"idleAction", L"throttle"))));
        if (msg.Find(L"otherAppAudioAction")) writeStr(L"Wallpaper", L"OtherAppAudioAction", OtherAppAudioActionKey(ParseOtherAppAudioAction(msg.GetString(L"otherAppAudioAction", L"mute"))));
        if (msg.Find(L"videoLoop")) writeStr(L"Wallpaper", L"VideoLoop", msg.GetBool(L"videoLoop", true) ? L"1" : L"0");
        if (msg.Find(L"videoMuted")) writeStr(L"Wallpaper", L"VideoMuted", msg.GetBool(L"videoMuted", true) ? L"1" : L"0");
        if (msg.Find(L"videoVolume")) writeFloat(L"VideoVolume", std::clamp(static_cast<float>(msg.GetNumber(L"videoVolume", 0.0)), 0.0f, 1.0f));
        if (msg.Find(L"videoRate")) writeFloat(L"VideoRate", std::clamp(static_cast<float>(msg.GetNumber(L"videoRate", 1.0)), 0.25f, 4.0f));
        if (msg.Find(L"syncWindowsAccent")) writeStr(L"Ecosystem", L"SyncWindowsAccent", msg.GetBool(L"syncWindowsAccent", false) ? L"1" : L"0");
        if (msg.Find(L"syncWindowsWallpaper")) writeStr(L"Ecosystem", L"SyncWindowsWallpaper", msg.GetBool(L"syncWindowsWallpaper", false) ? L"1" : L"0");
        text::FlushProfileCache(path);
    }
    NotifyWallpaperRuntimeReload();
}

std::wstring BuildDiagnosticsSummary() {
    const auto topology = QueryMonitorTopology();
    std::wstring text = DescribeMonitorTopology(topology);
    const fs::path path = WallpaperIniPath();
    if (!path.empty()) {
        const std::wstring mountMode = ReadIniText(path, L"Diagnostics", L"MountMode", L"");
        const std::wstring lastErr = ReadIniText(path, L"Diagnostics", L"LastMountError", L"");
        if (!mountMode.empty()) text += L"\n挂载模式：" + mountMode;
        if (!lastErr.empty()) text += L"\n最近诊断：" + lastErr;
    }
    return text;
}

constexpr wchar_t kRepoUrl[] = L"https://github.com/GoodLoongStudio/WhaleDesk";
constexpr wchar_t kIssuesUrl[] = L"https://github.com/GoodLoongStudio/WhaleDesk/issues";
constexpr wchar_t kPrivacyUrl[] = L"https://github.com/GoodLoongStudio/WhaleDesk/blob/main/docs/PRIVACY_POLICY.md";
constexpr wchar_t kNoticesUrl[] = L"https://github.com/GoodLoongStudio/WhaleDesk/blob/main/THIRD-PARTY-NOTICES.md";

#if defined(_M_ARM64) || defined(__aarch64__)
constexpr wchar_t kRuntimeArch[] = L"ARM64";
#else
constexpr wchar_t kRuntimeArch[] = L"x64";
#endif

fs::path CrashesDirectory() {
    const fs::path root = paths::StateRoot();
    return root.empty() ? fs::path{} : root / L"Crashes";
}

std::size_t CountCrashDumps() {
    const fs::path dir = CrashesDirectory();
    if (dir.empty()) return 0;
    std::error_code ec;
    if (!fs::is_directory(dir, ec) || ec) return 0;
    std::size_t count = 0;
    for (const auto& entry : fs::directory_iterator(dir, fs::directory_options::skip_permission_denied, ec)) {
        if (ec) break;
        if (entry.is_regular_file(ec) && _wcsicmp(entry.path().extension().c_str(), L".dmp") == 0) {
            ++count;
        }
        ec.clear();
    }
    return count;
}

std::wstring BuildAboutInfoJson() {
    const fs::path logsDir = whaledesk::RuntimeLogDirectory();
    const fs::path crashesDir = CrashesDirectory();
    const std::size_t crashCount = CountCrashDumps();
    const std::size_t mountCount = external_mounts::ConfiguredMountRoots(
        paths::StateFile(L"content-mounts.ini")).size();
    const auto backupSummary = backup::QueryBackupSummary();
    std::wostringstream ss;
    ss << L"{\"version\":" << JsonEscapeString(WHALEDESK_VERSION_WSTR)
       << L",\"company\":\"GoodLoongStudio\""
       << L",\"arch\":" << JsonEscapeString(kRuntimeArch)
       << L",\"logsDir\":" << JsonEscapeString(logsDir.wstring())
       << L",\"crashesDir\":" << JsonEscapeString(crashesDir.wstring())
       << L",\"crashCount\":" << crashCount
       << L",\"externalMountsCount\":" << mountCount
       << L",\"backupCount\":" << backupSummary.snapshotCount
       << L",\"latestBackupDate\":" << JsonEscapeString(backupSummary.latestDate)
       << L",\"backupsDir\":" << JsonEscapeString(backupSummary.backupRoot.wstring())
       << L",\"repoUrl\":" << JsonEscapeString(kRepoUrl)
       << L",\"issuesUrl\":" << JsonEscapeString(kIssuesUrl)
       << L",\"privacyUrl\":" << JsonEscapeString(kPrivacyUrl)
       << L",\"noticesUrl\":" << JsonEscapeString(kNoticesUrl)
       << L",\"language\":" << JsonEscapeString(ui::LoadUiLanguage())
       << L"}";
    return ss.str();
}

bool WriteUtf8FileRedacted(const fs::path& src, const fs::path& dst, std::size_t maxBytes) {
    std::error_code ec;
    if (src.empty() || !fs::is_regular_file(src, ec) || ec) return false;
    const std::uintmax_t fileSize = fs::file_size(src, ec);
    if (ec) return false;
    std::ifstream in(src, std::ios::binary);
    if (!in) return false;
    std::string raw;
    if (fileSize > maxBytes) {
        in.seekg(static_cast<std::streamoff>(fileSize - maxBytes));
        raw.resize(maxBytes);
    } else {
        raw.resize(static_cast<std::size_t>(fileSize));
    }
    if (!raw.empty()) in.read(raw.data(), static_cast<std::streamsize>(raw.size()));
    const std::string redacted = whaledesk::log_policy::RedactSecretsUtf8(raw);
    fs::create_directories(dst.parent_path(), ec);
    std::ofstream out(dst, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(redacted.data(), static_cast<std::streamsize>(redacted.size()));
    return out.good();
}

bool ExportDiagnosticsZip(
    std::wstring* outPath,
    std::uintmax_t* outSize,
    std::size_t* outFiles,
    std::wstring* error) {
    if (outPath) outPath->clear();
    if (outSize) *outSize = 0;
    if (outFiles) *outFiles = 0;
    if (error) error->clear();

    SYSTEMTIME now{};
    GetLocalTime(&now);
    wchar_t stamp[64]{};
    swprintf_s(stamp, L"%04u%02u%02u-%02u%02u%02u",
               now.wYear, now.wMonth, now.wDay,
               now.wHour, now.wMinute, now.wSecond);

    std::error_code ec;
    const fs::path stagingDir = fs::temp_directory_path(ec) /
        (L"WhaleDesK-Diag-" + std::wstring(stamp) + L"-" + std::to_wstring(GetCurrentProcessId()));
    fs::remove_all(stagingDir, ec);
    fs::create_directories(stagingDir, ec);
    if (ec) {
        if (error) *error = L"无法创建临时诊断目录。";
        return false;
    }

    auto cleanup = [&]() {
        std::error_code rmEc;
        fs::remove_all(stagingDir, rmEc);
    };

    const fs::path logsDir = whaledesk::RuntimeLogDirectory();
    const fs::path crashesDir = CrashesDirectory();
    const auto mountRoots = external_mounts::ConfiguredMountRoots(paths::StateFile(L"content-mounts.ini"));

    std::ostringstream summary;
    summary << "WhaleDesK Diagnostic Bundle\r\n"
            << "Timestamp: " << log::WideToUtf8(stamp) << "\r\n"
            << "Version: " << log::WideToUtf8(WHALEDESK_VERSION_WSTR) << "\r\n"
            << "Architecture: " << log::WideToUtf8(kRuntimeArch) << "\r\n"
            << "Company: GoodLoongStudio\r\n"
            << "LogsDir: " << log::WideToUtf8(logsDir.wstring()) << "\r\n"
            << "CrashesDir: " << log::WideToUtf8(crashesDir.wstring()) << "\r\n"
            << "ExternalMountsCount: " << mountRoots.size() << "\r\n\r\n"
            << "--- Display & Runtime ---\r\n"
            << log::WideToUtf8(BuildDiagnosticsSummary()) << "\r\n\r\n"
            << "--- Crash Dumps (metadata only) ---\r\n";

    std::size_t includedFiles = 0;
    if (!crashesDir.empty() && fs::is_directory(crashesDir, ec) && !ec) {
        for (const auto& entry : fs::directory_iterator(crashesDir, fs::directory_options::skip_permission_denied, ec)) {
            if (ec) break;
            if (!entry.is_regular_file(ec)) { ec.clear(); continue; }
            if (_wcsicmp(entry.path().extension().c_str(), L".dmp") == 0) {
                const auto bytes = entry.file_size(ec);
                summary << log::WideToUtf8(entry.path().filename().wstring())
                        << " (" << (ec ? 0 : bytes) << " bytes)\r\n";
            }
            ec.clear();
        }
        const fs::path crashSummary = crashesDir / L"crash-summary.log";
        if (WriteUtf8FileRedacted(crashSummary, stagingDir / L"crashes" / L"crash-summary.log", 2 * 1024 * 1024)) {
            ++includedFiles;
        }
    }
    ec.clear();

    {
        const std::string redactedSummary = whaledesk::log_policy::RedactSecretsUtf8(summary.str());
        std::ofstream out(stagingDir / L"diagnostics-summary.txt", std::ios::binary | std::ios::trunc);
        if (!out) {
            cleanup();
            if (error) *error = L"无法写入诊断摘要文件。";
            return false;
        }
        out.write(redactedSummary.data(), static_cast<std::streamsize>(redactedSummary.size()));
        if (out.good()) ++includedFiles;
    }

    if (!logsDir.empty() && fs::is_directory(logsDir, ec) && !ec) {
        constexpr std::size_t kMaxSingleLogBytes = 4 * 1024 * 1024;
        for (const auto& entry : fs::directory_iterator(logsDir, fs::directory_options::skip_permission_denied, ec)) {
            if (ec) break;
            if (!entry.is_regular_file(ec)) { ec.clear(); continue; }
            if (_wcsicmp(entry.path().extension().c_str(), L".log") == 0) {
                if (WriteUtf8FileRedacted(entry.path(), stagingDir / L"logs" / entry.path().filename(), kMaxSingleLogBytes)) {
                    ++includedFiles;
                }
            }
            ec.clear();
        }
    }

    fs::path destDir;
    PWSTR downloadsRaw = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads, KF_FLAG_DEFAULT, nullptr, &downloadsRaw)) && downloadsRaw) {
        destDir = downloadsRaw;
        CoTaskMemFree(downloadsRaw);
    }
    if (destDir.empty() || !fs::is_directory(destDir, ec)) {
        destDir = logsDir.empty() ? fs::temp_directory_path(ec) : logsDir;
    }
    ec.clear();
    const fs::path zipPath = destDir / (L"WhaleDesK-Diagnostics-" + std::wstring(stamp) + L".zip");
    if (!content::WhaleContentArchive::PackDirectory(stagingDir, zipPath, error)) {
        cleanup();
        return false;
    }
    cleanup();

    const std::uintmax_t zipBytes = fs::file_size(zipPath, ec);
    if (outPath) *outPath = zipPath.wstring();
    if (outSize) *outSize = ec ? 0 : zipBytes;
    if (outFiles) *outFiles = includedFiles;
    log::Info(L"UI.ControlCenter", L"已导出脱敏诊断包: " + zipPath.wstring());
    return true;
}

std::wstring SanitizeApiKey(std::wstring value) {
    value.erase(std::remove_if(value.begin(), value.end(), [](wchar_t ch) {
        return ch == L'\r' || ch == L'\n';
    }), value.end());
    value = settings_detail::Trim(std::move(value));
    if (value.size() >= 7) {
        std::wstring prefix = value.substr(0, 7);
        std::transform(prefix.begin(), prefix.end(), prefix.begin(), [](wchar_t ch) {
            return static_cast<wchar_t>(std::towlower(ch));
        });
        if (prefix == L"bearer ") {
            value = settings_detail::Trim(value.substr(7));
        }
    }
    return value;
}

bool IsLocalApiHint(std::wstring_view url, std::wstring_view serviceType) {
    auto lower = [](std::wstring_view s) {
        std::wstring out(s);
        std::transform(out.begin(), out.end(), out.begin(), [](wchar_t ch) {
            return static_cast<wchar_t>(std::towlower(ch));
        });
        return out;
    };
    const std::wstring lu = lower(url);
    const std::wstring lt = lower(serviceType);
    return lt.find(L"ollama") != std::wstring::npos ||
           lu.find(L"127.0.0.1") != std::wstring::npos ||
           lu.find(L"localhost") != std::wstring::npos ||
           lu.find(L"[::1]") != std::wstring::npos ||
           lu.find(L"0.0.0.0") != std::wstring::npos;
}

std::wstring NormalizeApiBaseUrl(std::wstring url, std::wstring_view serviceType) {
    url = settings_detail::Trim(std::move(url));
    if (url.empty()) return url;
    if (url.find(L"://") == std::wstring::npos) {
        url = (IsLocalApiHint(url, serviceType) ? L"http://" : L"https://") + url;
    }
    while (url.size() > 1 && url.back() == L'/') url.pop_back();
    return url;
}

bool HasHttpScheme(const std::wstring& url) {
    std::wstring prefix = url.substr(0, 8);
    std::transform(prefix.begin(), prefix.end(), prefix.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(ch));
    });
    return prefix.rfind(L"http://", 0) == 0 || prefix.rfind(L"https://", 0) == 0;
}

bool ProfileConfigured(const settings_detail::ApiProfileStore& store, const settings_detail::ApiProfile& p) {
    if (p.baseUrl.empty() || p.model.empty()) return false;
    return !p.NeedsKey() || store.HasKey(p);
}

std::wstring BuildAiProfilesJson() {
    settings_detail::ApiProfileStore store;
    const auto profiles = store.Load();
    std::wstring out = L"{\"profiles\":[";
    for (std::size_t i = 0; i < profiles.size(); ++i) {
        const auto& p = profiles[i];
        if (i > 0) out.push_back(L',');
        const bool hasKey = store.HasKey(p);
        const bool hasImgKey = !store.ImageKey(p).empty();
        out += L"{\"id\":" + JsonEscapeString(p.id)
             + L",\"name\":" + JsonEscapeString(p.name)
             + L",\"serviceType\":" + JsonEscapeString(p.serviceType)
             + L",\"baseUrl\":" + JsonEscapeString(p.baseUrl)
             + L",\"model\":" + JsonEscapeString(p.model)
             + L",\"imageBaseUrl\":" + JsonEscapeString(p.imageBaseUrl)
             + L",\"imageModel\":" + JsonEscapeString(p.imageModel)
             + L",\"hasKey\":" + (hasKey ? L"true" : L"false")
             + L",\"hasImageKey\":" + (hasImgKey ? L"true" : L"false")
             + L",\"configured\":" + (ProfileConfigured(store, p) ? L"true" : L"false")
             + L",\"lastOk\":" + (p.lastOk ? L"true" : L"false")
             + L",\"lastMessage\":" + JsonEscapeString(p.lastMessage)
             + L"}";
    }
    out += L"]}";
    return out;
}

std::wstring BuildSkillsJson(const std::wstring& domain) {
    const fs::path root = paths::ExecutableDirectory();
    const fs::path skillPath = root.empty() ? fs::path{} : root / L"skills" / L"whaledesk-creator" / L"SKILL.md";
    std::wstring spec = ReadTextFileUtf8(skillPath);
    if (spec.empty()) {
        spec = L"未在安装目录中找到 skills/whaledesk-creator/SKILL.md。\n在线地址：" + std::wstring(skill_share::kSkillRawUrl);
    }
    const std::wstring prefix = domain == L"widget" ? L"【桌面小组件创作模式】\r\n" : L"【动态壁纸创作模式】\r\n";
    return L"{\"prompt\":" + JsonEscapeString(prefix + skill_share::ExternalAgentPrompt())
         + L",\"install\":" + JsonEscapeString(skill_share::InstallGuideText())
         + L",\"spec\":" + JsonEscapeString(spec) + L"}";
}

struct AsyncRpcReply {
    int id{};
    bool ok{};
    std::wstring payload;
};

struct DeferredAction {
    enum class Kind { ImportFile, ImportPath, ConfigureWeb, ConfigureWidget, OpenCreator, OpenLiveLog };
    Kind kind{Kind::ImportFile};
    std::wstring arg;
};

} // namespace

std::wstring ControlCenterJsonEscape(std::wstring_view value) {
    return JsonEscapeString(value);
}

std::wstring BuildWindowsBackgroundCompatJson() {
    const auto bgType = desktop_compat::QueryWindowsBackgroundType();
    const bool conflicting = desktop_compat::IsConflictingWindowsBackground(bgType);
    const bool dismissed = desktop_compat::IsBackgroundCompatWarningDismissed();
    std::wstring out = L"{\"type\":";
    out += JsonEscapeString(desktop_compat::WindowsBackgroundTypeKey(bgType));
    out += L",\"conflicting\":";
    out += conflicting ? L"true" : L"false";
    out += L",\"dismissed\":";
    out += dismissed ? L"true" : L"false";
    out += L"}";
    return out;
}

std::wstring ControlCenterPerformanceJson() {
    return ReadPerformanceJson();
}

std::wstring BuildSafeModeJson() {
    const auto sm = safe_mode::ReadSafeModeStatus();
    std::wstring out = L"{\"active\":";
    out += sm.active ? L"true" : L"false";
    out += L",\"consecutiveCrashes\":";
    out += std::to_wstring(sm.consecutiveCrashes);
    out += L",\"lastScene\":";
    out += JsonEscapeString(sm.lastScene);
    out += L",\"reason\":";
    out += JsonEscapeString(sm.lastReason);
    out += L"}";
    return out;
}

std::wstring ControlCenterBackgroundCompatJson() {
    return BuildWindowsBackgroundCompatJson();
}

std::wstring ControlCenterSafeModeJson() {
    return BuildSafeModeJson();
}

std::wstring ControlCenterDiagnosticsSummary() {
    return BuildDiagnosticsSummary();
}

struct WallpaperControlCenterWebUi::Impl {
    HWND parent{};
    HWND host{};
    Delegate* delegate{};
    ComPtr<ICoreWebView2Environment> environment;
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> webview;
    std::shared_ptr<std::atomic<bool>> alive{std::make_shared<std::atomic<bool>>(true)};
    bool initializing{};
    bool overlayActive{};
    bool failed{};
    bool hidden{true};
    bool firstPaintReady{};
    bool cloakedForReveal{};
    std::wstring pendingTab;

    Impl(HWND parentWindow, Delegate* del) : parent(parentWindow), delegate(del) {}

    ~Impl() {
        alive->store(false);
        UncloakParent(false);
        ReleaseWebView();
        if (host && IsWindow(host)) DestroyWindow(host);
        host = nullptr;
    }

    bool HasUiBundle() const {
        std::error_code ec;
        return fs::is_regular_file(paths::ExecutableDirectory() / L"UI" / L"index.html", ec);
    }

    std::wstring BuildEntryUrl() const {
        const auto mode = ui::LoadUiThemeMode();
        const bool dark = ui::ResolveDarkModeActive(mode);
        const std::wstring lang = ui::LoadUiLanguage();
        std::wstring url = std::wstring(kUiEntryUrl)
            + L"?theme=" + (dark ? L"dark" : L"light")
            + L"&themeMode=" + ui::UiThemeModeKey(mode)
            + L"&lang=" + lang;
        if (!pendingTab.empty()) {
            url += L"&tab=" + pendingTab;
        }
        return url;
    }

    void UncloakParent(bool bringToFront) {
        if (host && IsWindow(host)) KillTimer(host, kRevealFallbackTimerId);
        if (!cloakedForReveal) return;
        cloakedForReveal = false;
        ui::SetWindowCloaked(parent, false);
        if (bringToFront && parent && IsWindow(parent) && !hidden) {
            SetForegroundWindow(parent);
        }
    }

    bool PrepareCloakedShow() {
        if (failed || (webview && firstPaintReady) || !HasUiBundle() || !parent || !IsWindow(parent)) {
            return false;
        }
        if (!ui::SetWindowCloaked(parent, true)) return false;
        cloakedForReveal = true;
        return true;
    }

    static LRESULT CALLBACK HostProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
        auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            const auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            self = static_cast<Impl*>(cs->lpCreateParams);
            if (self) {
                self->host = hwnd;
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            }
        }
        if (!self) return DefWindowProcW(hwnd, message, wParam, lParam);

        switch (message) {
        case WM_SIZE:
            self->SyncControllerBounds();
            return 0;
        case WM_TIMER:
            if (wParam == kRevealFallbackTimerId) {
                KillTimer(hwnd, kRevealFallbackTimerId);
                self->UncloakParent(!self->hidden);
                return 0;
            }
            if (wParam == kIdleReleaseTimerId) {
                KillTimer(hwnd, kIdleReleaseTimerId);
                if (self->hidden || !self->parent || !IsWindowVisible(self->parent)) {
                    log::Info(L"UI.ControlCenter", L"窗口隐藏超时，自动释放 WebView2 以回收内存");
                    self->ReleaseWebView();
                }
                return 0;
            }
            break;
        case kAsyncReplyMessage: {
            std::unique_ptr<AsyncRpcReply> reply(reinterpret_cast<AsyncRpcReply*>(lParam));
            if (reply) self->PostJson(JsonResponse(reply->id, reply->ok, reply->payload));
            return 0;
        }
        case kDeferredActionMessage: {
            std::unique_ptr<DeferredAction> act(reinterpret_cast<DeferredAction*>(lParam));
            if (act && self->delegate) {
                switch (act->kind) {
                case DeferredAction::Kind::ImportFile: self->delegate->ImportWallpaperFileDeferred(); break;
                case DeferredAction::Kind::ImportPath: self->delegate->ImportPathDeferred(act->arg); break;
                case DeferredAction::Kind::ConfigureWeb: self->delegate->ConfigureWebWallpaperDeferred(act->arg); break;
                case DeferredAction::Kind::ConfigureWidget: self->delegate->ConfigureWidgetDeferred(act->arg); break;
                case DeferredAction::Kind::OpenCreator: self->delegate->OpenCreatorDeferred(act->arg); break;
                case DeferredAction::Kind::OpenLiveLog: self->delegate->OpenLiveLogDeferred(); break;
                }
                if (act->kind == DeferredAction::Kind::ImportFile ||
                    act->kind == DeferredAction::Kind::ImportPath ||
                    act->kind == DeferredAction::Kind::ConfigureWidget) {
                    self->PostEvent(L"stateChanged", L"{}");
                }
            }
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            const bool dark = ui::ResolveDarkModeActive();
            HBRUSH br = CreateSolidBrush(dark ? RGB(13, 17, 23) : RGB(245, 247, 251));
            FillRect(dc, &rc, br);
            DeleteObject(br);
            EndPaint(hwnd, &ps);
            return 0;
        }
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    bool EnsureHostWindow() {
        if (host && IsWindow(host)) return true;
        if (!parent || !IsWindow(parent)) return false;

        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.hInstance = reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(parent, GWLP_HINSTANCE));
        wc.lpfnWndProc = &Impl::HostProc;
        wc.lpszClassName = kWebHostClass;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        RegisterClassExW(&wc);

        RECT rc{};
        GetClientRect(parent, &rc);
        host = CreateWindowExW(
            0, kWebHostClass, L"", WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
            0, 0, std::max<int>(1, rc.right - rc.left), std::max<int>(1, rc.bottom - rc.top),
            parent, nullptr, wc.hInstance, this);
        return host != nullptr;
    }

    void ApplyBackgroundColor() {
        if (!controller) return;
        ComPtr<ICoreWebView2Controller2> c2;
        if (SUCCEEDED(controller.As(&c2)) && c2) {
            const bool dark = ui::ResolveDarkModeActive();
            const COREWEBVIEW2_COLOR bg = dark
                ? COREWEBVIEW2_COLOR{255, 13, 17, 23}
                : COREWEBVIEW2_COLOR{255, 245, 247, 251};
            c2->put_DefaultBackgroundColor(bg);
        }
    }

    void SyncControllerBounds() {
        if (!controller || !host) return;
        RECT rc{};
        if (GetClientRect(host, &rc)) controller->put_Bounds(rc);
    }

    void SyncBounds() {
        if (!parent || !host || !IsWindow(host)) return;
        RECT rc{};
        GetClientRect(parent, &rc);
        SetWindowPos(host, HWND_TOP, 0, 0,
                     std::max<int>(1, rc.right - rc.left),
                     std::max<int>(1, rc.bottom - rc.top),
                     SWP_NOACTIVATE | SWP_NOREDRAW);
        SyncControllerBounds();
    }

    void PostJson(const std::wstring& json) {
        if (!webview || json.empty()) return;
        webview->PostWebMessageAsJson(json.c_str());
    }

    void PostEvent(const wchar_t* name, const std::wstring& dataJson) {
        PostJson(JsonEvent(name, dataJson));
    }

    void PostDeferred(DeferredAction::Kind kind, std::wstring arg = {}) {
        if (!host || !IsWindow(host)) return;
        auto* act = new DeferredAction{kind, std::move(arg)};
        if (!PostMessageW(host, kDeferredActionMessage, 0, reinterpret_cast<LPARAM>(act))) {
            delete act;
        }
    }

    void ReleaseWebView() {
        if (host && IsWindow(host)) {
            KillTimer(host, kIdleReleaseTimerId);
            KillTimer(host, kRevealFallbackTimerId);
        }
        alive->store(false);
        alive = std::make_shared<std::atomic<bool>>(true);
        if (controller) controller->Close();
        webview.Reset();
        controller.Reset();
        environment.Reset();
        initializing = false;
        overlayActive = false;
        firstPaintReady = false;
        UncloakParent(false);
        if (host && IsWindow(host)) ShowWindow(host, SW_HIDE);
    }

    void MarkUnavailable(const wchar_t* reason) {
        log::Warn(L"UI.ControlCenter", std::wstring(L"WebView2 控制中心不可用，回退原生界面: ") + reason);
        failed = true;
        initializing = false;
        overlayActive = false;
        if (host && IsWindow(host)) ShowWindow(host, SW_HIDE);
        if (delegate) delegate->OnWebUiAvailabilityChanged(false);
        UncloakParent(!hidden);
    }

    void EnsureStarted() {
        if (failed || initializing || webview) return;
        if (!HasUiBundle()) {
            MarkUnavailable(L"UI/index.html 缺失");
            return;
        }
        if (!EnsureHostWindow()) {
            MarkUnavailable(L"无法创建子容器窗口");
            return;
        }
        ShowWindow(host, SW_SHOW);
        SyncBounds();
        if (cloakedForReveal) {
            SetTimer(host, kRevealFallbackTimerId, kRevealFallbackDelayMs, nullptr);
        }
        overlayActive = true;
        if (delegate) delegate->OnWebUiAvailabilityChanged(true);

        initializing = true;
        const fs::path userData = paths::EnsureDirectory(paths::WebView2Root() / L"ControlCenter");
        const auto token = alive;
        const HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(
            nullptr, userData.empty() ? nullptr : userData.c_str(), nullptr,
            Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
                [this, token](HRESULT envResult, ICoreWebView2Environment* env) -> HRESULT {
                    if (!token->load()) return S_OK;
                    if (FAILED(envResult) || !env || !host || !IsWindow(host)) {
                        MarkUnavailable(L"创建 WebView2 Environment 失败");
                        return S_OK;
                    }
                    environment = env;
                    return environment->CreateCoreWebView2Controller(
                        host,
                        Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                            [this, token](HRESULT ctrlResult, ICoreWebView2Controller* ctrl) -> HRESULT {
                                if (!token->load()) return S_OK;
                                if (FAILED(ctrlResult) || !ctrl || !host || !IsWindow(host)) {
                                    MarkUnavailable(L"创建 WebView2 Controller 失败");
                                    return S_OK;
                                }
                                controller = ctrl;
                                const HRESULT getHr = controller->get_CoreWebView2(webview.ReleaseAndGetAddressOf());
                                if (FAILED(getHr) || !webview) {
                                    MarkUnavailable(L"获取 CoreWebView2 失败");
                                    return S_OK;
                                }
                                ConfigureWebView(token);
                                ApplyBackgroundColor();
                                SyncBounds();
                                controller->put_IsVisible(hidden ? FALSE : TRUE);
                                initializing = false;
                                const std::wstring entryUrl = BuildEntryUrl();
                                if (FAILED(webview->Navigate(entryUrl.c_str()))) {
                                    MarkUnavailable(L"导航到控制中心页面失败");
                                    return S_OK;
                                }
                                return S_OK;
                            }).Get());
                }).Get());
        if (FAILED(hr)) MarkUnavailable(L"调用 CreateCoreWebView2EnvironmentWithOptions 失败");
    }

    void ConfigureWebView(const std::shared_ptr<std::atomic<bool>>& token) {
        ComPtr<ICoreWebView2Settings> settings;
        if (SUCCEEDED(webview->get_Settings(settings.GetAddressOf())) && settings) {
            wchar_t allowDevTools[8]{};
            const DWORD dtLen = GetEnvironmentVariableW(
                L"WHALEDESK_ALLOW_DEVTOOLS", allowDevTools, static_cast<DWORD>(std::size(allowDevTools)));
            const bool devToolsAllowed = (dtLen == 1 && allowDevTools[0] == L'1');
            settings->put_AreDevToolsEnabled(devToolsAllowed ? TRUE : FALSE);
            settings->put_IsStatusBarEnabled(FALSE);
            settings->put_AreDefaultContextMenusEnabled(FALSE);
            settings->put_IsZoomControlEnabled(FALSE);
            ComPtr<ICoreWebView2Settings3> s3;
            if (SUCCEEDED(settings.As(&s3)) && s3) {
                s3->put_AreBrowserAcceleratorKeysEnabled(FALSE);
            }
        }

        ComPtr<ICoreWebView2_3> wv3;
        if (SUCCEEDED(webview.As(&wv3)) && wv3) {
            const fs::path exeDir = paths::ExecutableDirectory();
            const fs::path uiDir = exeDir / L"UI";
            const fs::path assetsDir = exeDir / L"Assets";
            const fs::path libDir = paths::EnsureDirectory(paths::WallpaperLibraryRoot());
            const fs::path thumbsDir = paths::EnsureDirectory(paths::StateRoot() / L"ThumbCache");
            wv3->SetVirtualHostNameToFolderMapping(L"whaledesk.ui", uiDir.c_str(), COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_ALLOW);
            wv3->SetVirtualHostNameToFolderMapping(L"whaledesk.assets", assetsDir.c_str(), COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_ALLOW);
            if (!libDir.empty()) {
                wv3->SetVirtualHostNameToFolderMapping(L"whaledesk.lib", libDir.c_str(), COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_ALLOW);
            }
            if (!thumbsDir.empty()) {
                wv3->SetVirtualHostNameToFolderMapping(L"whaledesk.thumbs", thumbsDir.c_str(), COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_ALLOW);
            }
        }

        EventRegistrationToken navToken{};
        webview->add_NavigationStarting(
            Callback<ICoreWebView2NavigationStartingEventHandler>(
                [](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
                    if (!args) return S_OK;
                    LPWSTR uriRaw = nullptr;
                    if (SUCCEEDED(args->get_Uri(&uriRaw)) && uriRaw) {
                        const std::wstring uri(uriRaw);
                        CoTaskMemFree(uriRaw);
                        if (uri.rfind(kUiOrigin, 0) != 0) args->put_Cancel(TRUE);
                    }
                    return S_OK;
                }).Get(), &navToken);

        EventRegistrationToken newWinToken{};
        webview->add_NewWindowRequested(
            Callback<ICoreWebView2NewWindowRequestedEventHandler>(
                [](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT {
                    if (args) args->put_Handled(TRUE);
                    return S_OK;
                }).Get(), &newWinToken);

        EventRegistrationToken permToken{};
        webview->add_PermissionRequested(
            Callback<ICoreWebView2PermissionRequestedEventHandler>(
                [](ICoreWebView2*, ICoreWebView2PermissionRequestedEventArgs* args) -> HRESULT {
                    if (args) args->put_State(COREWEBVIEW2_PERMISSION_STATE_DENY);
                    return S_OK;
                }).Get(), &permToken);

        ComPtr<ICoreWebView2_4> wv4;
        if (SUCCEEDED(webview.As(&wv4)) && wv4) {
            EventRegistrationToken dlToken{};
            wv4->add_DownloadStarting(
                Callback<ICoreWebView2DownloadStartingEventHandler>(
                    [](ICoreWebView2*, ICoreWebView2DownloadStartingEventArgs* args) -> HRESULT {
                        if (args) { args->put_Cancel(TRUE); args->put_Handled(TRUE); }
                        return S_OK;
                    }).Get(), &dlToken);
        }

        EventRegistrationToken msgToken{};
        webview->add_WebMessageReceived(
            Callback<ICoreWebView2WebMessageReceivedEventHandler>(
                [this, token](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
                    if (!token->load() || !args) return S_OK;
                    LPWSTR rawJson = nullptr;
                    if (FAILED(args->get_WebMessageAsJson(&rawJson)) || !rawJson) return S_OK;
                    const std::wstring json(rawJson);
                    CoTaskMemFree(rawJson);
                    HandleMessage(json, args);
                    return S_OK;
                }).Get(), &msgToken);
    }

    void HandleDroppedFiles(ICoreWebView2WebMessageReceivedEventArgs* args) {
        ComPtr<ICoreWebView2WebMessageReceivedEventArgs2> args2;
        if (FAILED(args->QueryInterface(IID_PPV_ARGS(args2.GetAddressOf()))) || !args2) return;
        ComPtr<ICoreWebView2ObjectCollectionView> files;
        if (FAILED(args2->get_AdditionalObjects(files.GetAddressOf())) || !files) return;
        UINT32 count = 0;
        if (FAILED(files->get_Count(&count))) return;
        for (UINT32 i = 0; i < count; ++i) {
            ComPtr<IUnknown> unk;
            if (FAILED(files->GetValueAtIndex(i, unk.GetAddressOf())) || !unk) continue;
            ComPtr<ICoreWebView2File> file;
            if (FAILED(unk.As(&file)) || !file) continue;
            LPWSTR pathRaw = nullptr;
            if (SUCCEEDED(file->get_Path(&pathRaw)) && pathRaw) {
                const std::wstring path(pathRaw);
                CoTaskMemFree(pathRaw);
                if (!path.empty()) PostDeferred(DeferredAction::Kind::ImportPath, path);
            }
        }
    }

    void HandleMessage(const std::wstring& json, ICoreWebView2WebMessageReceivedEventArgs* args) {
        JsonValue msg;
        if (!JsonParser(json).Parse(msg) || msg.type != JsonValue::Type::Object) return;
        const int id = msg.GetInt(L"id", 0);
        const std::wstring action = msg.GetString(L"action");

        auto replyOk = [&](const std::wstring& data) { if (id > 0) PostJson(JsonResponse(id, true, data)); };
        auto replyErr = [&](const std::wstring& err) { if (id > 0) PostJson(JsonResponse(id, false, err)); };

        if (action == L"importDroppedFiles") {
            HandleDroppedFiles(args);
            return;
        }
        if (action == L"uiReady") {
            firstPaintReady = true;
            UncloakParent(!hidden);
            replyOk(L"{}");
            return;
        }
        if (action == L"getBootstrapState") {
            replyOk(delegate ? delegate->BuildBootstrapJson() : L"{}");
            return;
        }
        if (action == L"refreshWidgets") {
            replyOk(delegate ? delegate->BuildWidgetsJson() : L"{\"widgets\":[]}");
            return;
        }
        if (action == L"applyWallpaper") {
            std::wstring message;
            if (delegate && delegate->ApplyWallpaperById(msg.GetString(L"id"), msg.GetString(L"monitorId"), &message)) {
                replyOk(L"{\"message\":" + JsonEscapeString(message) + L"}");
            } else {
                replyErr(message.empty() ? L"应用壁纸失败。" : message);
            }
            return;
        }
        if (action == L"toggleFavorite") {
            std::wstring message;
            if (delegate && delegate->ToggleWallpaperFavorite(msg.GetString(L"id"), &message)) replyOk(L"{}");
            else replyErr(message.empty() ? L"更新收藏失败。" : message);
            return;
        }
        if (action == L"removeWallpaper") {
            std::wstring message;
            if (delegate && delegate->RemoveWallpaperById(msg.GetString(L"id"), &message)) replyOk(L"{}");
            else replyErr(message.empty() ? L"移出壁纸失败。" : message);
            return;
        }
        if (action == L"toggleWallpaperEnabled") {
            bool enabled = true;
            std::wstring message;
            if (delegate && delegate->ToggleWallpaperEnabled(&enabled, &message)) {
                replyOk(L"{\"enabled\":" + std::wstring(enabled ? L"true" : L"false")
                        + L",\"message\":" + JsonEscapeString(message) + L"}");
            } else {
                replyErr(message.empty() ? L"切换壁纸状态失败。" : message);
            }
            return;
        }
        if (action == L"importWallpaperFile") {
            PostDeferred(DeferredAction::Kind::ImportFile);
            replyOk(L"{}");
            return;
        }
        if (action == L"importWallpaperWeb") {
            std::wstring message;
            if (delegate && delegate->ImportWallpaperWebUrl(msg.GetString(L"url"), &message)) {
                replyOk(L"{\"message\":" + JsonEscapeString(message) + L"}");
            } else {
                replyErr(message.empty() ? L"添加网页壁纸失败。" : message);
            }
            return;
        }
        if (action == L"openWallpaperFolder") {
            if (delegate) delegate->OpenWallpaperFolder(msg.GetString(L"id"));
            replyOk(L"{}");
            return;
        }
        if (action == L"configureWebWallpaper") {
            PostDeferred(DeferredAction::Kind::ConfigureWeb, msg.GetString(L"id"));
            replyOk(L"{}");
            return;
        }
        if (action == L"createWidgetPreset") {
            std::wstring message;
            if (delegate && delegate->CreateWidgetPresetByKey(msg.GetString(L"preset"), &message)) {
                replyOk(L"{\"message\":" + JsonEscapeString(message) + L"}");
            } else {
                replyErr(message.empty() ? L"创建小组件失败。" : message);
            }
            return;
        }
        if (action == L"toggleWidget") {
            std::wstring message;
            if (delegate && delegate->ToggleWidgetById(msg.GetString(L"id"), msg.GetBool(L"enabled", true), &message)) replyOk(L"{}");
            else replyErr(message.empty() ? L"更新小组件失败。" : message);
            return;
        }
        if (action == L"removeWidget") {
            std::wstring message;
            if (delegate && delegate->RemoveWidgetById(msg.GetString(L"id"), &message)) replyOk(L"{}");
            else replyErr(message.empty() ? L"删除小组件失败。" : message);
            return;
        }
        if (action == L"configureWidget") {
            PostDeferred(DeferredAction::Kind::ConfigureWidget, msg.GetString(L"id"));
            replyOk(L"{}");
            return;
        }
        if (action == L"getPerformanceSettings") {
            replyOk(L"{\"performance\":" + ReadPerformanceJson()
                    + L",\"diagnostics\":" + JsonEscapeString(BuildDiagnosticsSummary()) + L"}");
            return;
        }
        if (action == L"savePerformanceSettings") {
            SavePerformanceFromJson(msg);
            replyOk(L"{\"performance\":" + ReadPerformanceJson()
                    + L",\"diagnostics\":" + JsonEscapeString(BuildDiagnosticsSummary()) + L"}");
            return;
        }
        if (action == L"videoAction") {
            NotifyWallpaperVideoAction(msg.GetInt(L"action", 0));
            replyOk(L"{}");
            return;
        }
        if (action == L"openAutomation") {
            if (!NotifyWallpaperShowAutomation()) {
                replyErr(L"壁纸运行时尚未就绪。");
                return;
            }
            replyOk(L"{}");
            return;
        }
        if (action == L"listAiProfiles") {
            replyOk(BuildAiProfilesJson());
            return;
        }
        if (action == L"getAiProfileKey") {
            settings_detail::ApiProfileStore store;
            const auto profiles = store.Load();
            const std::wstring targetId = msg.GetString(L"id");
            std::wstring key;
            for (const auto& p : profiles) {
                if (_wcsicmp(p.id.c_str(), targetId.c_str()) == 0) { key = store.Key(p); break; }
            }
            std::wstring masked;
            if (!key.empty()) {
                if (key.size() >= 8) {
                    masked = key.substr(0, 3) + L"••••" + key.substr(key.size() - 4);
                } else {
                    masked = L"••••••••";
                }
            }
            replyOk(L"{\"hasKey\":" + std::wstring(key.empty() ? L"false" : L"true")
                    + L",\"masked\":" + JsonEscapeString(masked) + L"}");
            return;
        }
        if (action == L"saveAiProfile") {
            settings_detail::ApiProfileStore store;
            auto profiles = store.Load();
            settings_detail::ApiProfile profile;
            profile.id = settings_detail::Trim(msg.GetString(L"id"));
            if (profile.id.empty()) profile.id = L"custom-" + std::to_wstring(GetTickCount64());
            profile.name = settings_detail::Trim(msg.GetString(L"name"));
            if (profile.name.empty()) profile.name = L"API 配置";
            profile.serviceType = settings_detail::Trim(msg.GetString(L"serviceType", L"OpenAI Compatible"));
            profile.baseUrl = NormalizeApiBaseUrl(msg.GetString(L"baseUrl"), profile.serviceType);
            profile.model = settings_detail::Trim(msg.GetString(L"model"));
            profile.imageBaseUrl = NormalizeApiBaseUrl(msg.GetString(L"imageBaseUrl"), profile.serviceType);
            profile.imageModel = settings_detail::Trim(msg.GetString(L"imageModel"));

            for (const auto& existing : profiles) {
                if (_wcsicmp(existing.id.c_str(), profile.id.c_str()) != 0 &&
                    _wcsicmp(existing.name.c_str(), profile.name.c_str()) == 0) {
                    replyErr(L"配置名称「" + profile.name + L"」已存在，请换一个名称。");
                    return;
                }
            }
            if (profile.baseUrl.empty()) { replyErr(L"请输入 Base URL。"); return; }
            if (!HasHttpScheme(profile.baseUrl)) { replyErr(L"Base URL 请以 http:// 或 https:// 开头。"); return; }
            if (!profile.imageBaseUrl.empty() && !HasHttpScheme(profile.imageBaseUrl)) {
                replyErr(L"Image Base URL 请以 http:// 或 https:// 开头。");
                return;
            }
            if (profile.model.empty()) { replyErr(L"请输入 Model，或点击「探测模型」。"); return; }
            if (api_url::UrlCarriesSecret(profile.baseUrl)) { replyErr(L"Base URL 里含疑似密钥参数；Key 请填到 API Key 字段。"); return; }
            if (api_url::UrlCarriesSecret(profile.imageBaseUrl)) { replyErr(L"Image Base URL 里含疑似密钥参数；请填到 Image API Key 字段。"); return; }

            const std::wstring rawKey = SanitizeApiKey(msg.GetString(L"apiKey"));
            std::wstring effectiveKey = rawKey == kStoredKeyMask ? store.Key(profile) : rawKey;
            if (profile.NeedsKey() && effectiveKey.empty()) { replyErr(L"请输入 API Key。"); return; }
            if (!effectiveKey.empty() && !settings_detail::HeaderSafeSecret(effectiveKey)) {
                replyErr(L"API Key 包含中文或不可见字符，请检查粘贴内容。");
                return;
            }
            if (!rawKey.empty() && rawKey != kStoredKeyMask) {
                if (!store.SaveKey(profile, rawKey)) {
                    replyErr(L"API Key 写入 Windows 凭据管理器失败（Win32=" + std::to_wstring(GetLastError()) + L"）。");
                    return;
                }
            } else if (!profile.NeedsKey() && rawKey.empty()) {
                store.SaveKey(profile, L"");
            }

            const std::wstring rawImgKey = SanitizeApiKey(msg.GetString(L"imageApiKey"));
            if (!rawImgKey.empty() && rawImgKey != kStoredKeyMask) {
                if (!settings_detail::HeaderSafeSecret(rawImgKey) || !store.SaveImageKey(profile, rawImgKey)) {
                    replyErr(L"Image API Key 保存失败或包含非法字符。");
                    return;
                }
            } else if (rawImgKey.empty()) {
                store.SaveImageKey(profile, L"");
            }

            profile.isDefault = false;
            profile.lastOk = true;
            profile.lastMessage = L"配置已保存。";
            store.Save(profile);
            if (msg.GetBool(L"makeDefault", false)) {
                store.MoveToFirst(profile.id);
            }
            api_profile_notifications::NotifyRuntimeConsumers();
            replyOk(L"{\"id\":" + JsonEscapeString(profile.id)
                    + L",\"message\":\"配置已保存。列表首个已配置项将作为默认 API。\"}");
            return;
        }
        if (action == L"setDefaultAiProfile") {
            settings_detail::ApiProfileStore store;
            const std::wstring targetId = settings_detail::Trim(msg.GetString(L"id"));
            if (targetId.empty() || !store.MoveToFirst(targetId)) {
                replyErr(L"未找到指定的 API 配置，请先保存后再设为默认。");
                return;
            }
            api_profile_notifications::NotifyRuntimeConsumers();
            replyOk(L"{\"id\":" + JsonEscapeString(targetId)
                    + L",\"message\":\"已设为默认 API 配置。\"}");
            return;
        }
        if (action == L"deleteAiProfile") {
            settings_detail::ApiProfileStore store;
            const auto profiles = store.Load();
            const std::wstring targetId = msg.GetString(L"id");
            for (const auto& p : profiles) {
                if (_wcsicmp(p.id.c_str(), targetId.c_str()) == 0) {
                    store.Remove(p);
                    api_profile_notifications::NotifyRuntimeConsumers();
                    break;
                }
            }
            replyOk(L"{}");
            return;
        }
        if (action == L"probeAiModels" || action == L"testAiConnection") {
            const bool isTest = action == L"testAiConnection";
            const std::wstring profileId = msg.GetString(L"id");
            const std::wstring serviceType = settings_detail::Trim(msg.GetString(L"serviceType", L"OpenAI Compatible"));
            const std::wstring baseUrl = NormalizeApiBaseUrl(msg.GetString(L"baseUrl"), serviceType);
            const std::wstring rawKey = SanitizeApiKey(msg.GetString(L"apiKey"));
            const auto token = alive;
            const HWND targetHwnd = host;
            std::thread([token, targetHwnd, id, isTest, profileId, serviceType, baseUrl, rawKey]() {
                settings_detail::ApiProfileStore store;
                settings_detail::ApiProfile temp;
                temp.id = profileId;
                temp.serviceType = serviceType;
                temp.baseUrl = baseUrl;
                const std::wstring key = (rawKey.empty() || rawKey == kStoredKeyMask) ? store.Key(temp) : rawKey;
                auto* reply = new AsyncRpcReply{};
                reply->id = id;
                if (baseUrl.empty()) {
                    reply->ok = false;
                    reply->payload = L"请先填写 Base URL。";
                } else if (!HasHttpScheme(baseUrl)) {
                    reply->ok = false;
                    reply->payload = L"Base URL 请以 http:// 或 https:// 开头。";
                } else if (temp.NeedsKey() && key.empty()) {
                    reply->ok = false;
                    reply->payload = L"请先填写 API Key。";
                } else if (!key.empty() && !settings_detail::HeaderSafeSecret(key)) {
                    reply->ok = false;
                    reply->payload = L"API Key 包含中文或不可见字符，请检查粘贴内容。";
                } else {
                    L3Agent agent;
                    const ModelProbeResult probe = agent.ProbeModels(baseUrl, key, false);
                    if (isTest) {
                        auto profiles = store.Load();
                        for (auto& p : profiles) {
                            if (_wcsicmp(p.id.c_str(), profileId.c_str()) == 0) {
                                p.lastOk = probe.ok;
                                p.lastMessage = probe.ok ? L"连接正常" : (probe.message.empty() ? L"连接测试失败。" : probe.message);
                                store.Save(p);
                                break;
                            }
                        }
                    }
                    if (!probe.ok) {
                        reply->ok = false;
                        reply->payload = probe.message.empty() ? L"连接或模型探测失败。" : probe.message;
                    } else {
                        std::wstring out = L"{\"recommendedModel\":" + JsonEscapeString(probe.recommendedModel)
                            + L",\"message\":" + JsonEscapeString(isTest ? L"连接正常" : (L"探测到 " + std::to_wstring(probe.models.size()) + L" 个模型"))
                            + L",\"models\":[";
                        for (std::size_t i = 0; i < probe.models.size(); ++i) {
                            if (i > 0) out.push_back(L',');
                            out += JsonEscapeString(probe.models[i]);
                        }
                        out += L"]}";
                        reply->ok = true;
                        reply->payload = std::move(out);
                    }
                }
                if (token->load() && targetHwnd && IsWindow(targetHwnd)) {
                    if (!PostMessageW(targetHwnd, kAsyncReplyMessage, 0, reinterpret_cast<LPARAM>(reply))) delete reply;
                } else {
                    delete reply;
                }
            }).detach();
            return;
        }
        if (action == L"getSkillsContent") {
            replyOk(BuildSkillsJson(msg.GetString(L"domain", L"wallpaper")));
            return;
        }
        if (action == L"copyText") {
            if (skill_share::CopyTextToClipboard(parent, msg.GetString(L"text"))) replyOk(L"{}");
            else replyErr(L"剪贴板正忙，请稍后重试。");
            return;
        }
        if (action == L"openSkillFolder") {
            const fs::path skillDir = paths::ExecutableDirectory() / L"skills" / L"whaledesk-creator";
            ShellExecuteW(parent, L"open", skillDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            replyOk(L"{}");
            return;
        }
        if (action == L"getLogs") {
            replyOk(ReadLogTailJson());
            return;
        }
        if (action == L"openLogsFolder") {
            const fs::path logDir = whaledesk::RuntimeLogPath(L"desktop-debug.log").parent_path();
            ShellExecuteW(parent, L"open", logDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            replyOk(L"{}");
            return;
        }
        if (action == L"openLiveLogWindow") {
            PostDeferred(DeferredAction::Kind::OpenLiveLog);
            replyOk(L"{}");
            return;
        }
        if (action == L"getAboutInfo") {
            replyOk(BuildAboutInfoJson());
            return;
        }
        if (action == L"exportDiagnostics") {
            std::wstring zipPath;
            std::uintmax_t zipSize = 0;
            std::size_t fileCount = 0;
            std::wstring err;
            if (ExportDiagnosticsZip(&zipPath, &zipSize, &fileCount, &err)) {
                replyOk(L"{\"path\":" + JsonEscapeString(zipPath)
                        + L",\"sizeBytes\":" + std::to_wstring(zipSize)
                        + L",\"fileCount\":" + std::to_wstring(fileCount) + L"}");
            } else {
                replyErr(err.empty() ? L"导出诊断包失败。" : err);
            }
            return;
        }
        if (action == L"openExternalUrl") {
            const std::wstring url = msg.GetString(L"url");
            if (url.rfind(L"https://github.com/GoodLoongStudio/WhaleDesk", 0) != 0) {
                replyErr(L"仅允许打开官方 GitHub 页面。");
                return;
            }
            ShellExecuteW(parent, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            replyOk(L"{}");
            return;
        }
        if (action == L"openDiagnosticFile") {
            const fs::path target(msg.GetString(L"path"));
            const std::wstring name = target.filename().wstring();
            std::error_code ec;
            if (name.rfind(L"WhaleDesK-Diagnostics-", 0) != 0 ||
                _wcsicmp(target.extension().c_str(), L".zip") != 0 ||
                target.wstring().find(L"..") != std::wstring::npos ||
                !fs::is_regular_file(target, ec)) {
                replyErr(L"无效的诊断包文件路径。");
                return;
            }
            const std::wstring arg = L"/select,\"" + target.wstring() + L"\"";
            ShellExecuteW(parent, L"open", L"explorer.exe", arg.c_str(), nullptr, SW_SHOWNORMAL);
            replyOk(L"{}");
            return;
        }
        if (action == L"openLocalDoc") {
            const std::wstring doc = msg.GetString(L"doc");
            const fs::path exeDir = paths::ExecutableDirectory();
            std::error_code ec;
            fs::path localCandidate;
            const wchar_t* fallbackUrl = nullptr;
            if (doc == L"privacy") {
                const fs::path p1 = exeDir / L"docs" / L"PRIVACY_POLICY.md";
                const fs::path p2 = exeDir / L"PRIVACY_POLICY.md";
                localCandidate = fs::is_regular_file(p1, ec) ? p1 : (fs::is_regular_file(p2, ec) ? p2 : fs::path{});
                fallbackUrl = kPrivacyUrl;
            } else if (doc == L"notices") {
                const fs::path p1 = exeDir / L"THIRD-PARTY-NOTICES.md";
                localCandidate = fs::is_regular_file(p1, ec) ? p1 : fs::path{};
                fallbackUrl = kNoticesUrl;
            } else {
                replyErr(L"未知文档类型。");
                return;
            }
            if (!localCandidate.empty()) {
                ShellExecuteW(parent, L"open", localCandidate.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            } else if (fallbackUrl) {
                ShellExecuteW(parent, L"open", fallbackUrl, nullptr, nullptr, SW_SHOWNORMAL);
            }
            replyOk(L"{}");
            return;
        }
        if (action == L"openCreator") {
            PostDeferred(DeferredAction::Kind::OpenCreator, msg.GetString(L"domain", L"wallpaper"));
            replyOk(L"{}");
            return;
        }
        if (action == L"setLanguage") {
            const std::wstring lang = msg.GetString(L"language", L"zh-CN");
            ui::SaveUiLanguage(lang);
            replyOk(L"{\"language\":" + JsonEscapeString(ui::LoadUiLanguage()) + L"}");
            return;
        }
        if (action == L"openOnboarding") {
            const fs::path exe = paths::ExecutableDirectory() / L"WhaleDesK.exe";
            std::error_code ec;
            if (!fs::is_regular_file(exe, ec) || ec) {
                replyErr(L"未找到 WhaleDesK.exe 主程序。");
                return;
            }
            ShellExecuteW(parent, L"open", exe.c_str(), L"--onboarding",
                          exe.parent_path().c_str(), SW_SHOWNORMAL);
            replyOk(L"{}");
            return;
        }
        if (action == L"setAutoStart") {
            if (IsPackagedProcess()) {
                ShellExecuteW(parent, L"open", L"ms-settings:startupapps", nullptr, nullptr, SW_SHOWNORMAL);
                replyErr(L"商店版请在打开的 Windows 启动项设置中切换。");
                return;
            }
            const bool enabled = msg.GetBool(L"enabled", false);
            std::wstring err;
            if (!SetUnpackagedAutoStartEnabled(enabled, &err)) {
                replyErr(err.empty() ? L"无法修改开机启动设置。" : err);
                return;
            }
            const bool actual = IsUnpackagedAutoStartEnabled();
            replyOk(L"{\"autoStart\":" + std::wstring(actual ? L"true" : L"false") + L"}");
            return;
        }
        if (action == L"openWindowsStartupSettings") {
            ShellExecuteW(parent, L"open", L"ms-settings:startupapps", nullptr, nullptr, SW_SHOWNORMAL);
            replyOk(L"{}");
            return;
        }
        if (action == L"identifyMonitors") {
            const auto topology = QueryMonitorTopology();
            ShowMonitorIdentifyOverlays(GetModuleHandleW(nullptr));
            replyOk(L"{\"count\":" + std::to_wstring(topology.monitors.size()) + L"}");
            return;
        }
        if (action == L"getWindowsBackgroundCompat") {
            replyOk(BuildWindowsBackgroundCompatJson());
            return;
        }
        if (action == L"openWindowsBackgroundSettings") {
            desktop_compat::OpenWindowsBackgroundSettings(parent);
            replyOk(L"{}");
            return;
        }
        if (action == L"dismissBackgroundCompatWarning") {
            desktop_compat::SetBackgroundCompatWarningDismissed(msg.GetBool(L"dismissed", true));
            replyOk(BuildWindowsBackgroundCompatJson());
            return;
        }
        if (action == L"exitSafeMode") {
            safe_mode::ExitSafeMode();
            if (msg.GetBool(L"restore", true)) {
                NotifyWallpaperRuntimeEnabled(true);
            }
            replyOk(BuildSafeModeJson());
            return;
        }
        if (action == L"openConfigBackupsFolder") {
            const fs::path backupDir = paths::EnsureDirectory(backup::BackupRootDirectory());
            if (!backupDir.empty()) {
                ShellExecuteW(parent, L"open", backupDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            }
            replyOk(L"{}");
            return;
        }
        if (action == L"runConfigBackupNow") {
            backup::EnsureDailyConfigBackup();
            const auto summary = backup::QueryBackupSummary();
            std::wstring out = L"{\"count\":" + std::to_wstring(summary.snapshotCount)
                + L",\"latestDate\":" + JsonEscapeString(summary.latestDate)
                + L",\"backupsDir\":" + JsonEscapeString(summary.backupRoot.wstring()) + L"}";
            replyOk(out);
            return;
        }
        if (action == L"setThemeMode") {
            const ui::UiThemeMode mode = ui::ParseUiThemeMode(msg.GetString(L"mode", L"dark"));
            ui::SaveUiThemeMode(mode);
            const bool resolvedDark = ui::ResolveDarkModeActive(mode);
            ui::ApplyModernWindowChrome(parent, resolvedDark);
            ApplyBackgroundColor();
            if (delegate) delegate->OnThemeModeUpdated(resolvedDark);
            ui::NotifyUiThemeChanged();
            replyOk(L"{\"themeMode\":" + JsonEscapeString(ui::UiThemeModeKey(mode))
                    + L",\"resolvedDark\":" + (resolvedDark ? L"true" : L"false") + L"}");
            return;
        }

        replyErr(L"未知操作: " + action);
    }
};

WallpaperControlCenterWebUi::WallpaperControlCenterWebUi(HWND parentWindow, Delegate* delegate)
    : impl_(std::make_unique<Impl>(parentWindow, delegate)) {}

WallpaperControlCenterWebUi::~WallpaperControlCenterWebUi() = default;

void WallpaperControlCenterWebUi::OnWindowShown() {
    impl_->hidden = false;
    if (impl_->host && IsWindow(impl_->host)) KillTimer(impl_->host, kIdleReleaseTimerId);
    if (impl_->failed) return;
    if (impl_->webview) {
        ComPtr<ICoreWebView2_3> wv3;
        if (SUCCEEDED(impl_->webview.As(&wv3)) && wv3) wv3->Resume();
        if (impl_->controller) impl_->controller->put_IsVisible(TRUE);
        ShowWindow(impl_->host, SW_SHOW);
        impl_->SyncBounds();
        impl_->ApplyBackgroundColor();
        impl_->PostEvent(L"stateChanged", L"{}");
        if (!impl_->pendingTab.empty()) {
            impl_->PostEvent(L"selectTab", L"{\"tab\":" + JsonEscapeString(impl_->pendingTab) + L"}");
        }
        return;
    }
    if (impl_->initializing && impl_->cloakedForReveal && impl_->host && IsWindow(impl_->host)) {
        SetTimer(impl_->host, kRevealFallbackTimerId, kRevealFallbackDelayMs, nullptr);
    }
    impl_->EnsureStarted();
}

void WallpaperControlCenterWebUi::OnWindowHidden() {
    impl_->hidden = true;
    impl_->UncloakParent(false);
    if (!impl_->webview) return;
    ComPtr<ICoreWebView2_3> wv3;
    if (SUCCEEDED(impl_->webview.As(&wv3)) && wv3) {
        wv3->TrySuspend(
            Callback<ICoreWebView2TrySuspendCompletedHandler>(
                [](HRESULT, BOOL) -> HRESULT { return S_OK; }).Get());
    }
    if (impl_->controller) impl_->controller->put_IsVisible(FALSE);
    if (impl_->host && IsWindow(impl_->host)) {
        SetTimer(impl_->host, kIdleReleaseTimerId, kIdleReleaseDelayMs, nullptr);
    }
}

void WallpaperControlCenterWebUi::SyncBounds() {
    impl_->SyncBounds();
}

void WallpaperControlCenterWebUi::NotifyStateChanged() {
    if (impl_->webview && !impl_->hidden) impl_->PostEvent(L"stateChanged", L"{}");
}

void WallpaperControlCenterWebUi::NotifyThemeChanged() {
    if (!impl_->webview) return;
    const auto mode = ui::LoadUiThemeMode();
    const bool dark = ui::ResolveDarkModeActive(mode);
    impl_->ApplyBackgroundColor();
    impl_->PostEvent(
        L"themeChanged",
        L"{\"themeMode\":" + JsonEscapeString(ui::UiThemeModeKey(mode))
            + L",\"resolvedDark\":" + (dark ? L"true" : L"false") + L"}");
}

void WallpaperControlCenterWebUi::SelectTab(std::wstring_view tab) {
    if (!IsValidControlCenterTabKey(tab)) return;
    impl_->pendingTab.assign(tab);
    if (impl_->webview) {
        impl_->PostEvent(L"selectTab", L"{\"tab\":" + JsonEscapeString(impl_->pendingTab) + L"}");
    }
}

void WallpaperControlCenterWebUi::NotifyToast(const std::wstring& message, bool ok) {
    if (!impl_->webview) return;
    impl_->PostEvent(
        L"toast",
        L"{\"message\":" + JsonEscapeString(message)
            + L",\"kind\":" + JsonEscapeString(ok ? L"ok" : L"err") + L"}");
}

bool WallpaperControlCenterWebUi::PrepareCloakedShow() {
    return impl_ && impl_->PrepareCloakedShow();
}

bool WallpaperControlCenterWebUi::CanUseWebUi() const noexcept {
    return impl_ && !impl_->failed && impl_->HasUiBundle();
}

bool WallpaperControlCenterWebUi::IsOverlayActive() const noexcept {
    return impl_->overlayActive && !impl_->failed;
}

} // namespace whaledesk::wallpaper
