#pragma once

// WE-C6: Lightweight native Win32 modal dialog for editing Web wallpaper user
// parameters declared via sibling `parameters.json` or WE `project.json`.
// Saving overrides writes `<StateRoot>/web-params/<key>.json`, which triggers
// WebDesktopSurfaceChild's live file watcher to hot-push `applyUserProperties`.

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <locale>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "whaledesk/AppPaths.h"
#include "whaledesk/WhaleWebParameterStore.h"

namespace whaledesk::wallpaper {

namespace web_param_dialog_detail {

namespace fs = std::filesystem;

constexpr wchar_t kDialogClassName[] = L"WhaleDesK.Native.WebParamDialog";
constexpr int kBtnApplyId = 7401;
constexpr int kBtnResetId = 7402;
constexpr int kBtnCloseId = 7403;
constexpr int kControlBaseId = 7500;
constexpr std::size_t kMaxVisibleRows = 14;

inline std::wstring Utf8ToWide(std::string_view input) {
    if (input.empty()) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, input.data(), static_cast<int>(input.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<std::size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, input.data(), static_cast<int>(input.size()), out.data(), needed);
    return out;
}

inline std::string WideToUtf8(std::wstring_view input) {
    if (input.empty()) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, input.data(), static_cast<int>(input.size()),
                                           nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<std::size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, input.data(), static_cast<int>(input.size()),
                        out.data(), needed, nullptr, nullptr);
    return out;
}

inline bool ReadUtf8File(const fs::path& path, std::string* out) {
    if (!out || path.empty()) return false;
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (!in && !in.eof()) return false;
    *out = std::move(data);
    return true;
}

inline bool WriteUtf8File(const fs::path& path, std::string_view content) {
    if (path.empty()) return false;
    paths::EnsureDirectory(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    out.flush();
    return static_cast<bool>(out);
}

inline fs::path LocateSchemaPath(const std::wstring& htmlSource) {
    if (htmlSource.empty()) return {};
    std::error_code ec;
    const fs::path src(htmlSource);
    if (!fs::exists(src, ec) || !fs::is_regular_file(src, ec)) return {};
    const fs::path dir = src.parent_path();
    const fs::path p1 = dir / L"parameters.json";
    if (fs::exists(p1, ec) && fs::is_regular_file(p1, ec)) return p1;
    const fs::path p2 = dir / L"project.json";
    if (fs::exists(p2, ec) && fs::is_regular_file(p2, ec)) return p2;
    return {};
}

inline std::wstring FormatNumberWide(const WebParameterEntry& entry) {
    std::wostringstream ss;
    ss.imbue(std::locale::classic());
    if (entry.type == WebParameterType::Int) {
        ss << static_cast<long long>(std::llround(entry.numberValue));
    } else {
        ss << std::setprecision(4) << entry.numberValue;
    }
    return ss.str();
}

inline std::wstring ReadControlText(HWND hwnd) {
    const int len = GetWindowTextLengthW(hwnd);
    if (len <= 0) return {};
    std::wstring buf(static_cast<std::size_t>(len) + 1, L'\0');
    GetWindowTextW(hwnd, buf.data(), len + 1);
    buf.resize(static_cast<std::size_t>(len));
    return buf;
}

struct DialogState {
    WebParameterDocument doc;
    fs::path overridesPath;
    std::vector<HWND> controls;
    bool changed{false};
    bool closed{false};
    HFONT font{};

    void SyncControlsFromDoc() {
        const std::size_t count = (std::min)(doc.entries.size(), controls.size());
        for (std::size_t i = 0; i < count; ++i) {
            const auto& e = doc.entries[i];
            HWND ctrl = controls[i];
            if (!ctrl) continue;
            if (e.type == WebParameterType::Bool) {
                SendMessageW(ctrl, BM_SETCHECK, e.boolValue ? BST_CHECKED : BST_UNCHECKED, 0);
            } else if (e.type == WebParameterType::Float || e.type == WebParameterType::Int) {
                SetWindowTextW(ctrl, FormatNumberWide(e).c_str());
            } else {
                SetWindowTextW(ctrl, Utf8ToWide(e.textValue).c_str());
            }
        }
    }

    void ReadControlsIntoDoc() {
        const std::size_t count = (std::min)(doc.entries.size(), controls.size());
        for (std::size_t i = 0; i < count; ++i) {
            auto& e = doc.entries[i];
            HWND ctrl = controls[i];
            if (!ctrl) continue;
            if (e.type == WebParameterType::Bool) {
                e.boolValue = (SendMessageW(ctrl, BM_GETCHECK, 0, 0) == BST_CHECKED);
            } else if (e.type == WebParameterType::Float || e.type == WebParameterType::Int) {
                const std::string utf8 = WideToUtf8(ReadControlText(ctrl));
                std::istringstream ss(utf8);
                ss.imbue(std::locale::classic());
                double parsed = e.numberValue;
                if ((ss >> parsed) && std::isfinite(parsed)) {
                    e.numberValue = parsed;
                    detail::ClampEntryValue(e);
                }
            } else {
                e.textValue = WideToUtf8(ReadControlText(ctrl));
            }
        }
    }
};

inline LRESULT CALLBACK DialogWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* state = reinterpret_cast<DialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        state = static_cast<DialogState*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        return TRUE;
    }
    if (!state) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
    case WM_COMMAND: {
        const int id = LOWORD(wParam);
        if (id == kBtnApplyId) {
            state->ReadControlsIntoDoc();
            state->SyncControlsFromDoc();
            if (WriteUtf8File(state->overridesPath, SerializeWebParameterOverrides(state->doc))) {
                state->changed = true;
            }
            return 0;
        }
        if (id == kBtnResetId) {
            ResetWebParametersToDefaults(&state->doc);
            state->SyncControlsFromDoc();
            if (WriteUtf8File(state->overridesPath, SerializeWebParameterOverrides(state->doc))) {
                state->changed = true;
            }
            return 0;
        }
        if (id == kBtnCloseId || id == IDCANCEL) {
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    }
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        state->closed = true;
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace web_param_dialog_detail

inline bool ShowWebWallpaperParameterDialog(
    HINSTANCE instance,
    HWND owner,
    const std::wstring& title,
    const std::wstring& htmlSource,
    const std::wstring& itemId,
    std::wstring* status = nullptr) {
    using namespace web_param_dialog_detail;

    const fs::path schemaPath = LocateSchemaPath(htmlSource);
    if (schemaPath.empty()) {
        if (status) *status = L"该 Web 壁纸未提供 parameters.json 或 project.json 参数配置。";
        MessageBoxW(owner,
                    L"该 Web 壁纸目录下未找到 parameters.json 或 project.json，暂无可调参数。",
                    L"Web 壁纸参数设置", MB_OK | MB_ICONINFORMATION);
        return false;
    }

    std::string schemaJson;
    WebParameterDocument doc;
    if (!ReadUtf8File(schemaPath, &schemaJson) || !ParseWebParameterSchema(schemaJson, &doc) || doc.entries.empty()) {
        if (status) *status = L"Web 壁纸参数配置文件解析失败或没有参数项。";
        MessageBoxW(owner,
                    L"参数配置文件解析失败或不包含可编辑参数。",
                    L"Web 壁纸参数设置", MB_OK | MB_ICONWARNING);
        return false;
    }

    const fs::path stateRoot = paths::EnsureStateRoot();
    const fs::path overridesPath = stateRoot.empty()
        ? fs::path{}
        : (stateRoot / L"web-params" / (SanitizeWebParamFileKey(itemId) + L".json"));
    std::error_code ec;
    if (!overridesPath.empty() && fs::exists(overridesPath, ec)) {
        std::string overridesJson;
        if (ReadUtf8File(overridesPath, &overridesJson)) {
            ApplyWebParameterOverrides(overridesJson, &doc);
        }
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = instance;
    wc.lpfnWndProc = &DialogWndProc;
    wc.lpszClassName = kDialogClassName;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    RegisterClassExW(&wc);

    DialogState state;
    state.doc = std::move(doc);
    state.overridesPath = overridesPath;
    state.font = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));

    const std::size_t rowCount = (std::min)(state.doc.entries.size(), kMaxVisibleRows);
    const int clientW = 460;
    const int rowH = 34;
    const int clientH = 24 + static_cast<int>(rowCount) * rowH + 54;
    RECT wr{0, 0, clientW, clientH};
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    AdjustWindowRectEx(&wr, style, FALSE, WS_EX_DLGMODALFRAME);
    const int winW = wr.right - wr.left;
    const int winH = wr.bottom - wr.top;

    int posX = CW_USEDEFAULT;
    int posY = CW_USEDEFAULT;
    if (owner && IsWindow(owner)) {
        RECT ownerRc{};
        if (GetWindowRect(owner, &ownerRc)) {
            posX = ownerRc.left + ((ownerRc.right - ownerRc.left) - winW) / 2;
            posY = ownerRc.top + ((ownerRc.bottom - ownerRc.top) - winH) / 2;
        }
    }

    const std::wstring caption = title.empty() ? L"Web 壁纸参数设置" : (L"Web 参数设置 - " + title);
    HWND dlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME, kDialogClassName, caption.c_str(), style,
        posX, posY, winW, winH, owner, nullptr, instance, &state);
    if (!dlg) return false;

    auto setFont = [&](HWND h) {
        if (h && state.font) SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(state.font), TRUE);
    };

    state.controls.resize(rowCount, nullptr);
    for (std::size_t i = 0; i < rowCount; ++i) {
        const auto& e = state.doc.entries[i];
        const int y = 16 + static_cast<int>(i) * rowH;
        std::wstring label = Utf8ToWide(e.label);
        if (e.hasRange && (e.type == WebParameterType::Float || e.type == WebParameterType::Int)) {
            std::wostringstream range;
            range.imbue(std::locale::classic());
            range << L" [" << std::setprecision(4) << e.minValue << L".." << e.maxValue << L"]";
            label += range.str();
        }
        const int ctrlId = kControlBaseId + static_cast<int>(i);
        if (e.type == WebParameterType::Bool) {
            HWND chk = CreateWindowExW(
                0, L"BUTTON", label.c_str(),
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                16, y + 2, clientW - 32, 24, dlg,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(ctrlId)), instance, nullptr);
            setFont(chk);
            state.controls[i] = chk;
        } else {
            HWND lbl = CreateWindowExW(
                0, L"STATIC", label.c_str(),
                WS_CHILD | WS_VISIBLE | SS_LEFT | SS_ENDELLIPSIS,
                16, y + 4, 210, 22, dlg, nullptr, instance, nullptr);
            setFont(lbl);
            HWND edit = CreateWindowExW(
                WS_EX_CLIENTEDGE, L"EDIT", L"",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                234, y + 1, clientW - 250, 24, dlg,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(ctrlId)), instance, nullptr);
            setFont(edit);
            state.controls[i] = edit;
        }
    }

    const int btnY = clientH - 40;
    HWND btnApply = CreateWindowExW(
        0, L"BUTTON", L"应用", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        clientW - 278, btnY, 82, 28, dlg,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kBtnApplyId)), instance, nullptr);
    HWND btnReset = CreateWindowExW(
        0, L"BUTTON", L"恢复默认", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        clientW - 188, btnY, 86, 28, dlg,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kBtnResetId)), instance, nullptr);
    HWND btnClose = CreateWindowExW(
        0, L"BUTTON", L"关闭", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        clientW - 94, btnY, 78, 28, dlg,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kBtnCloseId)), instance, nullptr);
    setFont(btnApply);
    setFont(btnReset);
    setFont(btnClose);

    state.SyncControlsFromDoc();

    const bool hadOwner = owner && IsWindow(owner);
    if (hadOwner) EnableWindow(owner, FALSE);
    ShowWindow(dlg, SW_SHOWNORMAL);
    UpdateWindow(dlg);

    MSG msg{};
    while (!state.closed && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    if (hadOwner) {
        EnableWindow(owner, TRUE);
        SetForegroundWindow(owner);
    }

    if (status && state.changed) {
        *status = L"已保存并实时推送 Web 壁纸参数。";
    }
    return state.changed;
}

} // namespace whaledesk::wallpaper
