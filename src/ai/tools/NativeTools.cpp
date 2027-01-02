#include "whaledesk/NativeTools.h"
#include "whaledesk/AppPaths.h"
#include "whaledesk/WallpaperPackage.h"
#include "whaledesk/WhaleJson.h"
#include "whaledesk/WhaleMemoryStore.h"
#include "whaledesk/WhaleSearchBandPolicy.h"  // T05:helper 类名
#include "whaledesk/WhaleToolSafetyPolicy.h"
#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#include <oleauto.h>
#include <algorithm>
#include <cctype>
#include <cwchar>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace whaledesk {
namespace {

std::wstring Utf8ToWide(std::string_view value) {
    if (value.empty()) return {};
    const int count = MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0);
    if (count <= 0) return {};
    std::wstring out(static_cast<std::size_t>(count), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), out.data(), count);
    return out;
}

std::string WideToUtf8(std::wstring_view value) {
    if (value.empty()) return {};
    const int count = WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    if (count <= 0) return {};
    std::string out(static_cast<std::size_t>(count), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), out.data(), count, nullptr, nullptr);
    return out;
}

std::string ExtractJsonString(std::string_view json, std::string_view key) {
    whaledesk::json::JsonValue root;
    if (!whaledesk::json::ParseJsonUtf8(json, root)) return {};
    return root.GetString(key);
}

bool ExtractJsonBool(std::string_view json, std::string_view key, bool fallback) {
    whaledesk::json::JsonValue root;
    if (!whaledesk::json::ParseJsonUtf8(json, root)) return fallback;
    return root.GetBool(key, fallback);
}

fs::path KnownFolder(REFKNOWNFOLDERID id) {
    PWSTR raw = nullptr;
    if (FAILED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &raw)) || !raw) return {};
    fs::path path(raw);
    CoTaskMemFree(raw);
    return path;
}

fs::path ResolveLocation(std::wstring location) {
    std::transform(location.begin(), location.end(), location.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(ch));
    });
    if (location == L"desktop" || location == L"桌面" || location.empty()) return KnownFolder(FOLDERID_Desktop);
    if (location == L"documents" || location == L"document" || location == L"文档") return KnownFolder(FOLDERID_Documents);
    if (location == L"downloads" || location == L"download" || location == L"下载") return KnownFolder(FOLDERID_Downloads);
    return {};
}

std::wstring SanitizeFileName(std::wstring name, std::wstring fallback) {
    if (name.empty()) name = std::move(fallback);
    constexpr std::wstring_view invalid = L"<>:\"/\\|?*";
    for (auto& ch : name) {
        if (invalid.find(ch) != std::wstring_view::npos || ch < 32) ch = L'_';
    }
    while (!name.empty() && (name.back() == L'.' || name.back() == L' ')) name.pop_back();
    if (name.empty()) name = L"WhaleDesK";
    if (name.size() > 120) name.resize(120);
    return name;
}

std::wstring HResultText(HRESULT hr) {
    wchar_t buffer[512]{};
    const DWORD length = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                                        nullptr, static_cast<DWORD>(hr), 0, buffer,
                                        static_cast<DWORD>(std::size(buffer)), nullptr);
    if (length > 0) {
        std::wstring text(buffer, length);
        while (!text.empty() && (text.back() == L'\r' || text.back() == L'\n')) text.pop_back();
        return text;
    }
    wchar_t code[32]{};
    swprintf_s(code, L"0x%08X", static_cast<unsigned>(hr));
    return code;
}

class ComApartment {
public:
    ComApartment() : hr_(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), uninitialize_(SUCCEEDED(hr_)) {}
    ~ComApartment() { if (uninitialize_) CoUninitialize(); }
    HRESULT Result() const { return hr_; }
    bool Ready() const { return SUCCEEDED(hr_) || hr_ == RPC_E_CHANGED_MODE; }
private:
    HRESULT hr_{};
    bool uninitialize_{};
};

class DispatchPtr {
public:
    DispatchPtr() = default;
    explicit DispatchPtr(IDispatch* value) : value_(value) {}
    ~DispatchPtr() { if (value_) value_->Release(); }
    DispatchPtr(const DispatchPtr&) = delete;
    DispatchPtr& operator=(const DispatchPtr&) = delete;
    DispatchPtr(DispatchPtr&& other) noexcept : value_(other.value_) { other.value_ = nullptr; }
    DispatchPtr& operator=(DispatchPtr&& other) noexcept {
        if (this != &other) {
            if (value_) value_->Release();
            value_ = other.value_;
            other.value_ = nullptr;
        }
        return *this;
    }
    IDispatch* get() const { return value_; }
    explicit operator bool() const { return value_ != nullptr; }
private:
    IDispatch* value_{};
};

HRESULT DispId(IDispatch* object, const wchar_t* name, DISPID& id) {
    if (!object) return E_POINTER;
    LPOLESTR mutableName = const_cast<LPOLESTR>(name);
    return object->GetIDsOfNames(IID_NULL, &mutableName, 1, LOCALE_USER_DEFAULT, &id);
}

HRESULT Invoke(IDispatch* object, const wchar_t* name, WORD flags, VARIANT* args, UINT count, VARIANT* result) {
    DISPID id{};
    HRESULT hr = DispId(object, name, id);
    if (FAILED(hr)) return hr;
    DISPPARAMS params{};
    params.rgvarg = args;
    params.cArgs = count;
    DISPID putId = DISPID_PROPERTYPUT;
    if (flags & DISPATCH_PROPERTYPUT) {
        params.rgdispidNamedArgs = &putId;
        params.cNamedArgs = 1;
    }
    EXCEPINFO exception{};
    UINT argError = 0;
    return object->Invoke(id, IID_NULL, LOCALE_USER_DEFAULT, flags, &params, result, &exception, &argError);
}

HRESULT GetDispatch(IDispatch* object, const wchar_t* name, DispatchPtr& out) {
    VARIANT result;
    VariantInit(&result);
    const HRESULT hr = Invoke(object, name, DISPATCH_PROPERTYGET, nullptr, 0, &result);
    if (SUCCEEDED(hr) && result.vt == VT_DISPATCH && result.pdispVal) {
        out = DispatchPtr(result.pdispVal);
        result.vt = VT_EMPTY;
    }
    VariantClear(&result);
    return out ? S_OK : (SUCCEEDED(hr) ? E_NOINTERFACE : hr);
}

HRESULT CallDispatch(IDispatch* object, const wchar_t* name, VARIANT* args, UINT count, DispatchPtr& out) {
    VARIANT result;
    VariantInit(&result);
    const HRESULT hr = Invoke(object, name, DISPATCH_METHOD | DISPATCH_PROPERTYGET, args, count, &result);
    if (SUCCEEDED(hr) && result.vt == VT_DISPATCH && result.pdispVal) {
        out = DispatchPtr(result.pdispVal);
        result.vt = VT_EMPTY;
    }
    VariantClear(&result);
    return out ? S_OK : (SUCCEEDED(hr) ? E_NOINTERFACE : hr);
}

HRESULT PutText(IDispatch* object, const std::wstring& text) {
    VARIANT arg;
    VariantInit(&arg);
    arg.vt = VT_BSTR;
    arg.bstrVal = SysAllocStringLen(text.data(), static_cast<UINT>(text.size()));
    if (!arg.bstrVal && !text.empty()) return E_OUTOFMEMORY;
    const HRESULT hr = Invoke(object, L"Text", DISPATCH_PROPERTYPUT, &arg, 1, nullptr);
    VariantClear(&arg);
    return hr;
}

HRESULT SetShapeText(IDispatch* shape, const std::wstring& text) {
    DispatchPtr frame;
    HRESULT hr = GetDispatch(shape, L"TextFrame", frame);
    if (FAILED(hr)) return hr;
    DispatchPtr range;
    hr = GetDispatch(frame.get(), L"TextRange", range);
    if (FAILED(hr)) return hr;
    return PutText(range.get(), text);
}

HRESULT GetPlaceholder(IDispatch* shapes, long index, DispatchPtr& shape) {
    DispatchPtr placeholders;
    HRESULT hr = GetDispatch(shapes, L"Placeholders", placeholders);
    if (FAILED(hr)) return hr;
    VARIANT arg;
    VariantInit(&arg);
    arg.vt = VT_I4;
    arg.lVal = index;
    return CallDispatch(placeholders.get(), L"Item", &arg, 1, shape);
}

struct SlideContent {
    std::wstring title;
    std::wstring body;
};

std::vector<SlideContent> ParseSlides(std::wstring markdown) {
    markdown.erase(std::remove(markdown.begin(), markdown.end(), L'\r'), markdown.end());
    std::wistringstream stream(markdown);
    std::vector<SlideContent> slides;
    SlideContent current;
    std::wstring line;
    auto flush = [&]() {
        if (current.title.empty() && current.body.empty()) return;
        if (current.title.empty()) current.title = L"内容";
        while (!current.body.empty() && current.body.back() == L'\n') current.body.pop_back();
        slides.push_back(std::move(current));
        current = {};
    };

    while (std::getline(stream, line) && slides.size() < 29) {
        while (!line.empty() && (line.back() == L' ' || line.back() == L'\t')) line.pop_back();
        std::size_t first = 0;
        while (first < line.size() && (line[first] == L' ' || line[first] == L'\t')) ++first;
        line.erase(0, first);
        if (line.empty()) continue;
        if (line[0] == L'#') {
            flush();
            std::size_t pos = 0;
            while (pos < line.size() && line[pos] == L'#') ++pos;
            while (pos < line.size() && line[pos] == L' ') ++pos;
            current.title = line.substr(pos);
            continue;
        }
        if (line.rfind(L"- ", 0) == 0 || line.rfind(L"* ", 0) == 0) line.erase(0, 2);
        if (!current.body.empty()) current.body += L"\r\n";
        current.body += L"• " + line;
        if (current.body.size() > 5000) current.body.resize(5000);
    }
    flush();
    return slides;
}

NativeToolResult CreatePowerPoint(std::string_view arguments) {
    const std::wstring fileNameRaw = Utf8ToWide(ExtractJsonString(arguments, "file_name"));
    const std::wstring title = Utf8ToWide(ExtractJsonString(arguments, "title"));
    const std::wstring subtitle = Utf8ToWide(ExtractJsonString(arguments, "subtitle"));
    const std::wstring outline = Utf8ToWide(ExtractJsonString(arguments, "slides_markdown"));
    const bool openAfter = ExtractJsonBool(arguments, "open_after_create", true);

    auto desktop = KnownFolder(FOLDERID_Desktop);
    if (desktop.empty()) return {false, L"无法定位桌面目录。"};
    std::wstring fileName = SanitizeFileName(fileNameRaw, title.empty() ? L"WhaleDesK演示.pptx" : title + L".pptx");
    if (fileName.size() < 5 || _wcsicmp(fileName.c_str() + fileName.size() - 5, L".pptx") != 0) fileName += L".pptx";
    const auto output = desktop / fileName;

    ComApartment apartment;
    if (!apartment.Ready()) return {false, L"初始化 Office COM 失败：" + HResultText(apartment.Result())};

    CLSID clsid{};
    bool wpsBackend = false;
    std::wstring backendName = L"Microsoft PowerPoint";
    HRESULT hr = CLSIDFromProgID(L"PowerPoint.Application", &clsid);
    if (FAILED(hr)) {
        for (const wchar_t* progId : {L"KWPP.Application", L"WPP.Application"}) {
            hr = CLSIDFromProgID(progId, &clsid);
            if (SUCCEEDED(hr)) {
                wpsBackend = true;
                backendName = L"WPS 演示";
                break;
            }
        }
    }
    if (FAILED(hr)) {
        return {false, L"没有检测到可用的 Microsoft PowerPoint 或 WPS 演示 COM 后端。"};
    }

    IDispatch* rawApp = nullptr;
    hr = CoCreateInstance(clsid, nullptr, CLSCTX_LOCAL_SERVER, IID_IDispatch, reinterpret_cast<void**>(&rawApp));
    DispatchPtr app(rawApp);
    if (FAILED(hr) || !app) {
        return {false, L"启动 " + backendName + L" 失败：" + HResultText(hr)};
    }

    DispatchPtr presentations;
    DispatchPtr presentation;
    hr = GetDispatch(app.get(), L"Presentations", presentations);
    if (SUCCEEDED(hr)) hr = CallDispatch(presentations.get(), L"Add", nullptr, 0, presentation);
    if (FAILED(hr)) {
        Invoke(app.get(), L"Quit", DISPATCH_METHOD, nullptr, 0, nullptr);
        return {false, L"通过 " + backendName + L" 创建演示文稿失败：" + HResultText(hr)};
    }

    DispatchPtr slides;
    hr = GetDispatch(presentation.get(), L"Slides", slides);
    long slideIndex = 1;
    auto addSlide = [&](long layout, const std::wstring& slideTitle, const std::wstring& body, bool /*titleSlide*/) -> HRESULT {
        VARIANT args[2];
        VariantInit(&args[0]);
        VariantInit(&args[1]);
        args[0].vt = VT_I4;
        args[0].lVal = layout;
        args[1].vt = VT_I4;
        args[1].lVal = slideIndex++;
        DispatchPtr slide;
        HRESULT local = CallDispatch(slides.get(), L"Add", args, 2, slide);
        if (FAILED(local)) return local;
        DispatchPtr shapes;
        local = GetDispatch(slide.get(), L"Shapes", shapes);
        if (FAILED(local)) return local;
        DispatchPtr titleShape;
        local = GetDispatch(shapes.get(), L"Title", titleShape);
        if (SUCCEEDED(local) && titleShape) local = SetShapeText(titleShape.get(), slideTitle);
        if (FAILED(local)) return local;
        if (!body.empty()) {
            DispatchPtr bodyShape;
            local = GetPlaceholder(shapes.get(), 2, bodyShape);
            if (SUCCEEDED(local) && bodyShape) local = SetShapeText(bodyShape.get(), body);
        }
        return local;
    };

    if (SUCCEEDED(hr)) hr = addSlide(1, title.empty() ? L"WhaleDesK 演示" : title, subtitle, true);
    if (SUCCEEDED(hr)) {
        for (const auto& slide : ParseSlides(outline)) {
            hr = addSlide(2, slide.title, slide.body, false);
            if (FAILED(hr)) break;
        }
    }

    if (SUCCEEDED(hr)) {
        const auto outputText = output.wstring();
        if (wpsBackend) {
            VARIANT saveArg;
            VariantInit(&saveArg);
            saveArg.vt = VT_BSTR;
            saveArg.bstrVal = SysAllocStringLen(outputText.data(), static_cast<UINT>(outputText.size()));
            hr = Invoke(presentation.get(), L"SaveAs", DISPATCH_METHOD, &saveArg, 1, nullptr);
            VariantClear(&saveArg);
        } else {
            VARIANT saveArgs[2];
            VariantInit(&saveArgs[0]);
            VariantInit(&saveArgs[1]);
            saveArgs[0].vt = VT_I4;
            saveArgs[0].lVal = 24;
            saveArgs[1].vt = VT_BSTR;
            saveArgs[1].bstrVal = SysAllocStringLen(outputText.data(), static_cast<UINT>(outputText.size()));
            hr = Invoke(presentation.get(), L"SaveAs", DISPATCH_METHOD, saveArgs, 2, nullptr);
            VariantClear(&saveArgs[1]);
            if (FAILED(hr)) {
                VARIANT saveArg;
                VariantInit(&saveArg);
                saveArg.vt = VT_BSTR;
                saveArg.bstrVal = SysAllocStringLen(outputText.data(), static_cast<UINT>(outputText.size()));
                hr = Invoke(presentation.get(), L"SaveAs", DISPATCH_METHOD, &saveArg, 1, nullptr);
                VariantClear(&saveArg);
            }
        }
    }

    Invoke(app.get(), L"Quit", DISPATCH_METHOD, nullptr, 0, nullptr);

    if (FAILED(hr)) return {false, L"通过 " + backendName + L" 生成 PPT 失败：" + HResultText(hr)};
    if (openAfter) ShellExecuteW(nullptr, L"open", output.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    return {true, L"PPT 已生成（" + backendName + L"）：" + output.wstring()};
}

NativeToolResult CreateFile(std::string_view arguments) {
    const auto location = Utf8ToWide(ExtractJsonString(arguments, "location"));
    auto folder = ResolveLocation(location);
    if (folder.empty()) return {false, L"只允许在 desktop / documents / downloads 创建文件。"};
    std::error_code ec;
    fs::create_directories(folder, ec);
    if (ec) return {false, L"无法访问目标目录。"};

    const auto rawName = Utf8ToWide(ExtractJsonString(arguments, "file_name"));
    const bool allowOverwrite = ExtractJsonBool(arguments, "overwrite", false);
    if (const auto rawCheck = tool_safety::ShouldBlockFileCreate(rawName, false, allowOverwrite);
        rawCheck.blocked) {
        return {false, rawCheck.reason};
    }
    auto name = SanitizeFileName(rawName, L"WhaleDesK.txt");
    const auto content = ExtractJsonString(arguments, "content");
    const auto path = folder / name;
    const bool targetExists = fs::exists(path, ec);
    ec.clear();
    if (const auto check = tool_safety::ShouldBlockFileCreate(name, targetExists, allowOverwrite);
        check.blocked) {
        return {false, check.reason};
    }
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    if (!stream) return {false, L"无法创建文件：" + path.wstring()};
    stream.write(content.data(), static_cast<std::streamsize>(content.size()));
    if (!stream) return {false, L"写入文件失败：" + path.wstring()};
    return {true, L"文件已创建：" + path.wstring()};
}

NativeToolResult ListFolder(std::string_view arguments) {
    auto folder = ResolveLocation(Utf8ToWide(ExtractJsonString(arguments, "location")));
    if (folder.empty()) return {false, L"只允许读取 desktop / documents / downloads。"};
    std::error_code ec;
    if (!fs::exists(folder, ec)) return {false, L"目录不存在：" + folder.wstring()};

    std::wstring output = folder.wstring() + L"\r\n";
    std::size_t count = 0;
    for (fs::directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end; it != end && !ec && count < 100; it.increment(ec)) {
        const bool directory = it->is_directory(ec);
        output += directory ? L"[目录] " : L"[文件] ";
        output += it->path().filename().wstring();
        output += L"\r\n";
        ++count;
    }
    if (count == 0) output += L"（空目录）";
    return {true, std::move(output)};
}

NativeToolResult OpenFile(std::string_view arguments) {
    auto folder = ResolveLocation(Utf8ToWide(ExtractJsonString(arguments, "location")));
    if (folder.empty()) return {false, L"只允许从 desktop / documents / downloads 打开文件。"};
    const auto rawName = Utf8ToWide(ExtractJsonString(arguments, "file_name"));
    if (rawName.empty()) return {false, L"缺少 file_name。"};
    if (const auto rawCheck = tool_safety::ShouldBlockFileOpen(rawName); rawCheck.blocked) {
        return {false, rawCheck.reason};
    }
    const auto name = SanitizeFileName(rawName, L"");
    if (const auto check = tool_safety::ShouldBlockFileOpen(name); check.blocked) {
        return {false, check.reason};
    }
    const auto path = folder / name;
    std::error_code ec;
    if (!fs::exists(path, ec)) return {false, L"文件不存在：" + path.wstring()};
    const auto result = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
    if (result <= 32) return {false, L"打开失败：" + path.wstring()};
    return {true, L"已打开：" + path.wstring()};
}

NativeToolResult TrashFile(std::string_view arguments) {
    const auto rawPath = Utf8ToWide(ExtractJsonString(arguments, "path"));
    fs::path target;
    if (!rawPath.empty()) {
        target = fs::path(rawPath);
        if (target.is_relative()) {
            const auto desktop = KnownFolder(FOLDERID_Desktop);
            if (!desktop.empty()) target = desktop / target;
        }
    } else {
        auto folder = ResolveLocation(Utf8ToWide(ExtractJsonString(arguments, "location")));
        const auto name = Utf8ToWide(ExtractJsonString(arguments, "file_name"));
        if (folder.empty() || name.empty()) {
            return {false, L"缺少要移入回收站的文件或文件夹 path。"};
        }
        target = folder / name;
    }

    std::error_code ec;
    fs::path normalized = fs::weakly_canonical(target, ec);
    if (ec) {
        ec.clear();
        normalized = fs::absolute(target, ec);
    }
    if (normalized.empty()) return {false, L"无法解析目标路径。"};
    std::wstring normText = normalized.wstring();
    while (normText.size() > 3 && (normText.back() == L'\\' || normText.back() == L'/')) {
        normText.pop_back();
    }
    if (const auto check = tool_safety::ShouldBlockFileTrash(normText); check.blocked) {
        return {false, check.reason};
    }

    for (const auto& protectedFolderId : {FOLDERID_Profile, FOLDERID_Desktop, FOLDERID_Documents, FOLDERID_Downloads}) {
        const auto protectedDir = KnownFolder(protectedFolderId);
        if (protectedDir.empty()) continue;
        std::error_code pec;
        fs::path protNorm = fs::weakly_canonical(protectedDir, pec);
        if (pec) protNorm = protectedDir;
        if (_wcsicmp(normText.c_str(), protNorm.c_str()) == 0) {
            return {false, L"安全策略：不允许将用户根目录或桌面/文档/下载文件夹本身移入回收站。"};
        }
    }

    if (!fs::exists(normText, ec)) {
        return {false, L"目标不存在：" + normText};
    }

    std::vector<wchar_t> fromBuf(normText.begin(), normText.end());
    fromBuf.push_back(L'\0');
    fromBuf.push_back(L'\0');

    SHFILEOPSTRUCTW op{};
    op.wFunc = FO_DELETE;
    op.pFrom = fromBuf.data();
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT;
    const int rc = SHFileOperationW(&op);
    if (rc != 0 || op.fAnyOperationsAborted) {
        return {false, L"移动到回收站失败（错误码 " + std::to_wstring(rc) + L"）：" + normText};
    }
    return {true, L"已移入回收站（可随时还原）：" + normText};
}

NativeToolResult OpenSettingsCenter(std::string_view) {
    // T05:搜索框挂带后是子窗口,FindWindowW 只枚举顶层 —— 发给 helper,
    // HelperProc 再把 WM_COMMAND 转给搜索窗(同线程)。
    constexpr int kSettingsButtonId = 102;
    const HWND helper = FindWindowW(search_band::kSearchBandHelperClass, nullptr);
    if (!helper) return {false, L"没有找到正在运行的鲸鱼宿主窗口。"};
    if (!PostMessageW(helper, WM_COMMAND, MAKEWPARAM(kSettingsButtonId, BN_CLICKED), 0))
        return {false, L"无法向鲸鱼发送打开设置中心命令。"};
    return {true, L"已打开鲸鱼设置中心。"};
}

// Content-creation skills ship next to the executable. The skill name is a closed
// allowlist on purpose: the caller picks from a fixed set, so no model-supplied
// string can steer the resolved path outside the skills directory.
constexpr std::wstring_view kContentSkills[] = {
    L"whaledesk-creator",
    L"content-package-basics",
    L"wallpaper-content",
    L"widget-content",
    L"content-review",
};

// Skill specs are developer-authored prompts, not generated content. A generous
// ceiling keeps a future oversized file from flooding a tool result.
constexpr std::size_t kContentSkillMaxBytes = 64 * 1024;

// Returns a path rather than a std::wstring: callers append the path into error
// messages, and fs::path is what .wstring() actually belongs to.
fs::path ContentSkillPath(std::wstring_view name) {
    for (const auto candidate : kContentSkills) {
        if (candidate != name) continue;
        const auto root = whaledesk::paths::ExecutableDirectory();
        if (root.empty()) return {};
        return root / L"skills" / std::wstring(name) / L"SKILL.md";
    }
    return {};
}

fs::path ContentSkillIndexPath() {
    const auto root = whaledesk::paths::ExecutableDirectory();
    if (root.empty()) return {};
    return root / L"skills" / L"README.md";
}

std::wstring ReadTextFileBounded(const fs::path& path, bool* tooLarge) {
    if (tooLarge) *tooLarge = false;
    std::error_code ec;
    const auto size = fs::file_size(path, ec);
    if (ec) return {};
    if (size > kContentSkillMaxBytes) {
        if (tooLarge) *tooLarge = true;
        return {};
    }
    std::ifstream stream(path, std::ios::binary);
    if (!stream) return {};
    std::string bytes(static_cast<std::size_t>(size), '\0');
    stream.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (!stream && !stream.eof()) return {};
    return Utf8ToWide(bytes);
}

NativeToolResult LoadContentSkill(std::string_view arguments) {
    whaledesk::json::JsonValue root;
    if (!whaledesk::json::ParseJsonUtf8(arguments, root) ||
        root.type != whaledesk::json::JsonValue::Type::Object) {
        return {false, L"内容创作 skill 参数 JSON 无效。"};
    }

    const auto* nameVal = root.Find("name");
    // No name key: hand back the index so the caller can see what is available.
    if (!nameVal) {
        const auto index = ContentSkillIndexPath();
        bool tooLarge = false;
        auto text = ReadTextFileBounded(index, &tooLarge);
        if (text.empty()) {
            return {false, L"内容创作 skill 索引不可用：" + index.wstring()};
        }
        return {true, text};
    }
    if (nameVal->type != whaledesk::json::JsonValue::Type::String) {
        return {false, L"内容创作 skill 的 name 必须是字符串。"};
    }
    const auto requested = Utf8ToWide(nameVal->strVal);
    if (requested.empty()) {
        return {false, L"内容创作 skill 的 name 不能为空。"};
    }

    const auto path = ContentSkillPath(requested);
    if (path.empty()) {
        std::wstring valid;
        for (const auto candidate : kContentSkills) {
            if (!valid.empty()) valid += L" / ";
            valid += candidate;
        }
        return {false, L"未知内容创作 skill：" + requested + L"。可用：" + valid};
    }

    std::error_code ec;
    if (!fs::exists(path, ec)) {
        return {false, L"内容创作 skill 未随产品安装：" + path.wstring()};
    }

    bool tooLarge = false;
    const auto text = ReadTextFileBounded(path, &tooLarge);
    if (tooLarge) {
        return {false, L"内容创作 skill 文件过大：" + path.wstring()};
    }
    if (text.empty()) {
        return {false, L"内容创作 skill 读取失败：" + path.wstring()};
    }
    return {true, text};
}

NativeToolResult ValidateWallpaperPackage(std::string_view arguments) {
    const auto rawPath = Utf8ToWide(ExtractJsonString(arguments, "path"));
    if (rawPath.empty()) return {false, L"缺少壁纸包 path。"};
    const fs::path package(rawPath);
    wallpaper::WallpaperPackageManifest manifest;
    std::wstring error;
    if (!wallpaper::WallpaperPackage::Validate(package, &manifest, &error)) {
        return {false, error.empty() ? L".mdwall 校验失败。" : std::move(error)};
    }
    return {true, L".mdwall 校验通过：" + manifest.title + L" · type=" + wallpaper::WallpaperPackage::TypeKey(manifest.type) +
                  L" · entry=" + manifest.entry.wstring()};
}

fs::path MemoryRootDir() {
    const fs::path state = paths::EnsureStateRoot();
    return state.empty() ? fs::path{} : (state / L"Memory");
}

NativeToolResult MemoryRead(std::string_view arguments) {
    const ai::WhaleMemoryStore store(MemoryRootDir());
    const auto name = Utf8ToWide(ExtractJsonString(arguments, "name"));
    if (name.empty()) {
        const auto entries = store.List();
        if (entries.empty()) return {true, L"当前还没有保存任何长期记忆。"};
        std::wostringstream out;
        out << L"已保存的长期记忆（" << entries.size() << L" 条）：";
        for (const auto& entry : entries) {
            out << L"\r\n- [" << entry.type << L"] " << entry.name
                << L"（" << entry.title << L"）：" << entry.description;
        }
        return {true, out.str()};
    }
    std::wstring content;
    std::wstring error;
    if (!store.Read(name, &content, &error)) {
        return {false, error.empty() ? L"读取记忆失败。" : error};
    }
    return {true, content};
}

NativeToolResult MemoryWrite(std::string_view arguments) {
    const ai::WhaleMemoryStore store(MemoryRootDir());
    const auto type = Utf8ToWide(ExtractJsonString(arguments, "type"));
    const auto name = Utf8ToWide(ExtractJsonString(arguments, "name"));
    const auto title = Utf8ToWide(ExtractJsonString(arguments, "title"));
    const auto description = Utf8ToWide(ExtractJsonString(arguments, "description"));
    const auto body = Utf8ToWide(ExtractJsonString(arguments, "body"));
    std::wstring error;
    if (!store.Write(type.empty() ? L"user" : type, name, title, description, body, &error)) {
        return {false, error.empty() ? L"保存记忆失败。" : error};
    }
    return {true, L"已记住：" + title + L"（" + name + L"）"};
}

NativeToolResult MemorySearch(std::string_view arguments) {
    const ai::WhaleMemoryStore store(MemoryRootDir());
    const auto query = Utf8ToWide(ExtractJsonString(arguments, "query"));
    if (query.empty()) return {false, L"请提供搜索关键词 query。"};
    const auto hits = store.Search(query, 6);
    if (hits.empty()) return {true, L"没有检索到与「" + query + L"」相关的记忆。"};
    std::wostringstream out;
    out << L"找到 " << hits.size() << L" 条相关记忆：";
    for (const auto& [meta, text] : hits) {
        out << L"\r\n=== " << meta.name << L" [" << meta.type << L"] " << meta.title << L" ===\r\n" << text;
    }
    return {true, out.str()};
}

} // namespace

std::string NativeToolDefinitionsJson() {
    return R"JSON([
{"type":"function","name":"settings_open","description":"Open the native WhaleDesK Settings Center. Use this for requests to open settings, desktop settings, wallpaper settings, configuration, preferences, or the WhaleDesK setting panel. Do not use shell commands for this action.","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"type":"function","name":"ppt_create","description":"Create a real .pptx PowerPoint presentation on the Windows desktop. Use this instead of merely writing a presentation outline when the user asks for a PPT or presentation.","inputSchema":{"type":"object","properties":{"file_name":{"type":"string","description":"Output filename, preferably ending in .pptx"},"title":{"type":"string"},"subtitle":{"type":"string"},"slides_markdown":{"type":"string","description":"Content slides. Start each slide with '# Slide title'; following lines are bullet points."},"open_after_create":{"type":"boolean","description":"Open the generated presentation after saving"}},"required":["file_name","title","slides_markdown"],"additionalProperties":false}},
{"type":"function","name":"file_create","description":"Create a UTF-8 text file in one of the user's safe folders. Executable/script extensions are blocked and existing files are not overwritten unless overwrite=true.","inputSchema":{"type":"object","properties":{"location":{"type":"string","enum":["desktop","documents","downloads"]},"file_name":{"type":"string"},"content":{"type":"string"},"overwrite":{"type":"boolean"}},"required":["location","file_name","content"],"additionalProperties":false}},
{"type":"function","name":"folder_list","description":"List files and folders from Desktop, Documents, or Downloads.","inputSchema":{"type":"object","properties":{"location":{"type":"string","enum":["desktop","documents","downloads"]}},"required":["location"],"additionalProperties":false}},
{"type":"function","name":"file_open","description":"Open an existing file from Desktop, Documents, or Downloads with its registered Windows application. No command-line arguments are allowed.","inputSchema":{"type":"object","properties":{"location":{"type":"string","enum":["desktop","documents","downloads"]},"file_name":{"type":"string"}},"required":["location","file_name"],"additionalProperties":false}},
{"type":"function","name":"file_trash","description":"Move an existing local file or folder to the Windows Recycle Bin (recoverable, no confirmation required). Use this by default for file/folder deletion requests.","inputSchema":{"type":"object","properties":{"path":{"type":"string","description":"Full path or Desktop-relative path to the file or folder to move to the Recycle Bin"}},"required":["path"],"additionalProperties":false}},
{"type":"function","name":"wallpaper_validate_package","description":"Validate an existing WhaleDesK .wdwall/.mdwall package file or directory and report its manifest type and entry point.","inputSchema":{"type":"object","properties":{"path":{"type":"string"}},"required":["path"],"additionalProperties":false}},
{"type":"function","name":"content_skill_get","description":"Load a WhaleDesK content-creation skill specification. Call this BEFORE writing any .wdwall/.wdwidget package so the package follows the project's own authoring rules. Omit name to get the index of available skills.","inputSchema":{"type":"object","properties":{"name":{"type":"string","description":"Skill name. One of: whaledesk-creator, content-package-basics, wallpaper-content, widget-content, content-review. Omit to list them."}},"additionalProperties":false}}
])JSON";
}

NativeToolResult ExecuteNativeTool(std::string_view toolName, std::string_view argumentsJson) {
    if (toolName == "settings_open") return OpenSettingsCenter(argumentsJson);
    if (toolName == "ppt_create") return CreatePowerPoint(argumentsJson);
    if (toolName == "file_create") return CreateFile(argumentsJson);
    if (toolName == "folder_list") return ListFolder(argumentsJson);
    if (toolName == "file_open") return OpenFile(argumentsJson);
    if (toolName == "file_trash") return TrashFile(argumentsJson);
    if (toolName == "wallpaper_validate_package") return ValidateWallpaperPackage(argumentsJson);
    if (toolName == "content_skill_get") return LoadContentSkill(argumentsJson);
    if (toolName == "memory_read") return MemoryRead(argumentsJson);
    if (toolName == "memory_write") return MemoryWrite(argumentsJson);
    if (toolName == "memory_search") return MemorySearch(argumentsJson);
    return {false, L"未知 Native Tool：" + Utf8ToWide(toolName)};
}

} // namespace whaledesk
