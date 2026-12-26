#include "whaledesk/NativeWidgetSettingsDialog.h"

#include "whaledesk/WidgetSettingsStore.h"
#include "whaledesk/NativeWindowTheme.h"

#include <commdlg.h>
#include <windowsx.h>

#include <algorithm>
#include <cstring>
#include <cwchar>
#include <string>
#include <utility>
#include <vector>

namespace whaledesk::wallpaper {
namespace {

constexpr wchar_t kDialogClass[] = L"WhaleDesK.NativeWidget.Settings";
constexpr int kRestoreId = 7601;
constexpr int kFirstFieldId = 7700;
constexpr int kFirstBrowseId = 7800;
constexpr int kCustomListId = 7900;
constexpr int kCustomKeyId = 7901;
constexpr int kCustomValueId = 7902;
constexpr int kCustomSetId = 7903;
constexpr int kCustomRemoveId = 7904;
constexpr int kCustomHintId = 7905;

struct Row {
    desktop::WidgetSettingDefinition definition;
    HWND control{};
    HWND browse{};
};

struct DialogState {
    HINSTANCE instance{};
    HWND owner{};
    HWND window{};
    NativeWidgetPreset preset{NativeWidgetPreset::GlassClock};
    std::wstring widgetId;
    std::vector<Row> rows;
    std::vector<desktop::WidgetCustomParameter> custom;
    std::vector<desktop::WidgetCustomParameter> customOrigin;
    HWND customList{};
    HWND customKey{};
    HWND customValue{};
    HWND customHint{};
    bool done{};
    bool changed{};
};

int S(HWND window, int px) {
    const UINT dpi = window ? std::max<UINT>(USER_DEFAULT_SCREEN_DPI, GetDpiForWindow(window))
                            : USER_DEFAULT_SCREEN_DPI;
    return MulDiv(px, static_cast<int>(dpi), USER_DEFAULT_SCREEN_DPI);
}

std::wstring ControlText(HWND control) {
    if (!control) return {};
    const int length = GetWindowTextLengthW(control);
    if (length <= 0) return {};
    std::wstring value(static_cast<std::size_t>(length) + 1, L'\0');
    GetWindowTextW(control, value.data(), length + 1);
    value.resize(static_cast<std::size_t>(length));
    return value;
}

void FillRow(Row& row, const std::wstring& value) {
    if (!row.control) return;
    switch (row.definition.type) {
    case desktop::WidgetSettingType::Boolean:
        SendMessageW(row.control, BM_SETCHECK, value == L"1" ? BST_CHECKED : BST_UNCHECKED, 0);
        break;
    case desktop::WidgetSettingType::Choice: {
        int selected = 0;
        for (std::size_t i = 0; i < row.definition.choices.size(); ++i) {
            if (row.definition.choices[i].value == value) {
                selected = static_cast<int>(i);
                break;
            }
        }
        SendMessageW(row.control, CB_SETCURSEL, selected, 0);
        break;
    }
    default:
        SetWindowTextW(row.control, value.c_str());
        break;
    }
}

std::wstring ReadRow(const Row& row) {
    switch (row.definition.type) {
    case desktop::WidgetSettingType::Boolean:
        return SendMessageW(row.control, BM_GETCHECK, 0, 0) == BST_CHECKED ? L"1" : L"0";
    case desktop::WidgetSettingType::Choice: {
        const int selected = static_cast<int>(SendMessageW(row.control, CB_GETCURSEL, 0, 0));
        if (selected < 0 || static_cast<std::size_t>(selected) >= row.definition.choices.size())
            return row.definition.defaultValue;
        return row.definition.choices[static_cast<std::size_t>(selected)].value;
    }
    default:
        return ControlText(row.control);
    }
}

void CenterOver(HWND window, HWND owner) {
    RECT ownerRect{};
    if (owner && IsWindow(owner) && GetWindowRect(owner, &ownerRect)) {
        RECT rect{};
        GetWindowRect(window, &rect);
        const int width = rect.right - rect.left;
        const int height = rect.bottom - rect.top;
        const int x = ownerRect.left + ((ownerRect.right - ownerRect.left) - width) / 2;
        const int y = ownerRect.top + ((ownerRect.bottom - ownerRect.top) - height) / 2;
        SetWindowPos(window, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        return;
    }
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const int width = 640;
    const int height = 520;
    SetWindowPos(window, nullptr,
                 work.left + ((work.right - work.left) - width) / 2,
                 work.top + ((work.bottom - work.top) - height) / 2,
                 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

// 自定义参数里的一条值该不该被接受。
// 模板键按模板校验;模板以外的键只校验键名,值原样留着,并在列表里标明不会生效。
bool ValidateCustomEntry(const DialogState& state,
                         std::wstring_view key,
                         std::wstring_view value,
                         std::wstring* normalized,
                         std::wstring* error) {
    if (error) error->clear();
    if (normalized) normalized->assign(value);
    if (!desktop::IsValidCustomParameterKey(key)) {
        if (error) *error = L"参数名只能用字母、数字和 . _ -,长度不超过 64。";
        return false;
    }
    const auto schema = desktop::WidgetSettingsForPreset(state.preset);
    const auto* definition = desktop::FindWidgetSetting(schema, key);
    if (!definition) return true;
    std::wstring validationError;
    const std::wstring text = desktop::NormalizeWidgetSettingValue(*definition, value, &validationError);
    if (!validationError.empty()) {
        if (error) *error = definition->label + L"：" + validationError;
        return false;
    }
    if (normalized) *normalized = text;
    return true;
}

void UpdateCustomHint(DialogState& state) {
    if (!state.customHint) return;
    const std::size_t total = state.custom.size();
    std::size_t unconsumed = 0;
    const auto schema = desktop::WidgetSettingsForPreset(state.preset);
    for (const auto& parameter : state.custom) {
        if (!desktop::FindWidgetSetting(schema, parameter.key)) ++unconsumed;
    }
    std::wstring text = L"共 " + std::to_wstring(total) + L" 条自定义参数";
    if (unconsumed > 0) {
        text += L"，其中 " + std::to_wstring(unconsumed) +
                L" 条这张卡片不消费（会保存，但不改变画面）";
    }
    text += L"。";
    SetWindowTextW(state.customHint, text.c_str());
}

void RefreshCustomList(DialogState& state) {
    if (!state.customList) return;
    SendMessageW(state.customList, LB_RESETCONTENT, 0, 0);
    const auto schema = desktop::WidgetSettingsForPreset(state.preset);
    for (const auto& parameter : state.custom) {
        std::wstring line = parameter.key + L" = " + parameter.value;
        if (!desktop::FindWidgetSetting(schema, parameter.key)) line += L"    （本卡片不消费）";
        SendMessageW(state.customList, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(line.c_str()));
    }
    UpdateCustomHint(state);
}

void BrowseForVideo(DialogState& state, Row& row) {
    wchar_t file[MAX_PATH]{};
    const std::wstring current = ControlText(row.control);
    if (!current.empty()) wcsncpy_s(file, current.c_str(), _TRUNCATE);
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = state.window;
    dialog.lpstrFilter = L"视频文件\0*.mp4;*.webm;*.mkv;*.avi;*.mov\0所有文件\0*.*\0";
    dialog.lpstrFile = file;
    dialog.nMaxFile = MAX_PATH;
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
    dialog.lpstrTitle = L"选择视频文件";
    if (GetOpenFileNameW(&dialog)) SetWindowTextW(row.control, file);
}

void RestoreDefaults(DialogState& state) {
    for (auto& row : state.rows) FillRow(row, row.definition.defaultValue);
}

void CloseDialog(DialogState& state, bool changed) {
    state.changed = changed;
    state.done = true;
    if (state.window && IsWindow(state.window)) DestroyWindow(state.window);
}

bool SaveDialog(DialogState& state) {
    std::vector<std::pair<std::wstring, std::wstring>> values;
    values.reserve(state.rows.size());
    for (auto& row : state.rows) {
        const std::wstring raw = ReadRow(row);
        std::wstring error;
        const std::wstring normalized =
            desktop::NormalizeWidgetSettingValue(row.definition, raw, &error);
        if (!error.empty()) {
            MessageBoxW(state.window, (row.definition.label + L"：" + error).c_str(),
                        L"设置没有保存", MB_OK | MB_ICONWARNING);
            SetFocus(row.control);
            return false;
        }
        if (row.definition.type == desktop::WidgetSettingType::FilePath &&
            !normalized.empty() &&
            GetFileAttributesW(normalized.c_str()) == INVALID_FILE_ATTRIBUTES) {
            MessageBoxW(state.window,
                        (row.definition.label + L"：找不到这个文件。").c_str(),
                        L"设置没有保存", MB_OK | MB_ICONWARNING);
            SetFocus(row.control);
            return false;
        }
        values.emplace_back(row.definition.key, normalized);
    }

    desktop::WidgetSettingsStore store;
    for (const auto& [key, value] : values) {
        std::wstring error;
        if (!store.Set(state.widgetId, key, value, &error)) {
            MessageBoxW(state.window, error.c_str(), L"设置没有保存", MB_OK | MB_ICONWARNING);
            return false;
        }
    }

    // 自定义参数按“原样 → 现在”的差集落盘:删掉的移除,其余的写入。
    for (const auto& original : state.customOrigin) {
        const bool stillThere = std::any_of(
            state.custom.begin(), state.custom.end(),
            [&](const auto& candidate) { return candidate.key == original.key; });
        if (!stillThere) {
            std::wstring error;
            store.RemoveCustomParameter(state.widgetId, state.preset, original.key, &error);
        }
    }
    for (const auto& parameter : state.custom) {
        std::wstring error;
        if (!store.SetCustomParameter(state.widgetId, state.preset, parameter.key,
                                      parameter.value, &error)) {
            MessageBoxW(state.window, error.c_str(), L"自定义参数没有保存", MB_OK | MB_ICONWARNING);
            return false;
        }
    }

    CloseDialog(state, true);
    return true;
}

void ApplyCustomEntry(DialogState& state) {
    const std::wstring key = ControlText(state.customKey);
    const std::wstring value = ControlText(state.customValue);
    std::wstring normalized;
    std::wstring error;
    if (!ValidateCustomEntry(state, key, value, &normalized, &error)) {
        MessageBoxW(state.window, error.c_str(), L"这条参数没有添加", MB_OK | MB_ICONWARNING);
        SetFocus(state.customKey);
        return;
    }
    const auto existing = std::find_if(
        state.custom.begin(), state.custom.end(),
        [&](const auto& candidate) { return candidate.key == key; });
    if (existing != state.custom.end()) {
        existing->value = normalized;
    } else {
        state.custom.push_back({key, normalized});
    }
    RefreshCustomList(state);
    SetWindowTextW(state.customKey, L"");
    SetWindowTextW(state.customValue, L"");
}

void RemoveSelectedCustom(DialogState& state) {
    if (!state.customList) return;
    const int selected = static_cast<int>(SendMessageW(state.customList, LB_GETCURSEL, 0, 0));
    if (selected < 0 || static_cast<std::size_t>(selected) >= state.custom.size()) return;
    state.custom.erase(state.custom.begin() + selected);
    RefreshCustomList(state);
}

void LoadSelectedCustom(DialogState& state) {
    if (!state.customList) return;
    const int selected = static_cast<int>(SendMessageW(state.customList, LB_GETCURSEL, 0, 0));
    if (selected < 0 || static_cast<std::size_t>(selected) >= state.custom.size()) return;
    SetWindowTextW(state.customKey, state.custom[static_cast<std::size_t>(selected)].key.c_str());
    SetWindowTextW(state.customValue, state.custom[static_cast<std::size_t>(selected)].value.c_str());
}

LRESULT CALLBACK DialogProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* state = reinterpret_cast<DialogState*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        state = static_cast<DialogState*>(create->lpCreateParams);
        if (state) {
            state->window = window;
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        }
        return DefWindowProcW(window, message, wParam, lParam);
    }
    if (!state) return DefWindowProcW(window, message, wParam, lParam);

    switch (message) {
    case WM_COMMAND: {
        const int id = LOWORD(wParam);
        if (id == IDOK) {
            if (HIWORD(wParam) == BN_CLICKED) SaveDialog(*state);
            return 0;
        }
        if (id == IDCANCEL) {
            CloseDialog(*state, false);
            return 0;
        }
        if (id == kRestoreId) {
            RestoreDefaults(*state);
            return 0;
        }
        if (id == kCustomSetId) {
            ApplyCustomEntry(*state);
            return 0;
        }
        if (id == kCustomRemoveId) {
            RemoveSelectedCustom(*state);
            return 0;
        }
        if (id == kCustomListId && HIWORD(wParam) == LBN_SELCHANGE) {
            // 选中一条就把它的键/值填回输入框:修改已有参数不用重新手敲。
            LoadSelectedCustom(*state);
            return 0;
        }
        if (id >= kFirstBrowseId && id < kFirstBrowseId + static_cast<int>(state->rows.size())) {
            BrowseForVideo(*state, state->rows[static_cast<std::size_t>(id - kFirstBrowseId)]);
            return 0;
        }
        return 0;
    }
    case WM_DRAWITEM: {
        // 分组标题用系统颜色画一行加粗文字;自绘比多建一种控件便宜。
        auto* item = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
        if (!item) return 0;
        wchar_t text[128]{};
        GetWindowTextW(item->hwndItem, text, static_cast<int>(std::size(text)));
        FillRect(item->hDC, &item->rcItem, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
        SetBkMode(item->hDC, TRANSPARENT);
        SetTextColor(item->hDC, RGB(90, 96, 110));
        const HFONT font = reinterpret_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
        const HGDIOBJ previous = SelectObject(item->hDC, font);
        RECT rect = item->rcItem;
        rect.left += 2;
        DrawTextW(item->hDC, text, -1, &rect, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        SelectObject(item->hDC, previous);
        return TRUE;
    }
    case WM_CLOSE:
        CloseDialog(*state, false);
        return 0;
    case WM_DESTROY:
        state->done = true;
        return 0;
    default:
        break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

void CreateRowControls(DialogState& state, HWND window, std::size_t index, int top, HFONT font) {
    Row& row = state.rows[index];
    const int margin = S(window, 18);
    const int labelWidth = S(window, 150);
    const int controlWidth = S(window, 250);
    const int browseWidth = S(window, 62);
    const int controlX = margin + labelWidth;

    CreateWindowExW(0, L"STATIC", row.definition.label.c_str(),
                    WS_CHILD | WS_VISIBLE | SS_LEFT,
                    margin, top + S(window, 8), labelWidth - S(window, 8), S(window, 20),
                    window, nullptr, state.instance, nullptr);

    if (row.definition.type == desktop::WidgetSettingType::Boolean) {
        row.control = CreateWindowExW(
            0, L"BUTTON", L"打开",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
            controlX, top + S(window, 6), controlWidth, S(window, 22),
            window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kFirstFieldId + index)),
            state.instance, nullptr);
    } else if (row.definition.type == desktop::WidgetSettingType::Choice) {
        row.control = CreateWindowExW(
            0, L"COMBOBOX", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
            controlX, top + S(window, 4), controlWidth, S(window, 200),
            window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kFirstFieldId + index)),
            state.instance, nullptr);
        for (const auto& choice : row.definition.choices) {
            SendMessageW(row.control, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(choice.label.c_str()));
        }
    } else {
        row.control = CreateWindowExW(
            WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL |
                (row.definition.type == desktop::WidgetSettingType::Integer ? ES_NUMBER : 0),
            controlX, top + S(window, 6), controlWidth, S(window, 24),
            window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kFirstFieldId + index)),
            state.instance, nullptr);
        if (row.definition.type == desktop::WidgetSettingType::FilePath) {
            row.browse = CreateWindowExW(
                0, L"BUTTON", L"浏览…",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                controlX + controlWidth + S(window, 6), top + S(window, 5),
                browseWidth, S(window, 25),
                window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kFirstBrowseId + index)),
                state.instance, nullptr);
        }
    }

    if (row.control) SendMessageW(row.control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    if (row.browse) SendMessageW(row.browse, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    FillRow(row, desktop::WidgetSettingsStore().GetString(
                      state.widgetId, state.preset, row.definition.key));
}

} // namespace

bool ShowNativeWidgetSettingsDialog(
    HINSTANCE instance,
    HWND owner,
    NativeWidgetPreset preset,
    std::wstring_view widgetId,
    std::wstring* status) {
    if (status) status->clear();
    auto schema = desktop::WidgetSettingsForPreset(preset);
    if (schema.empty()) return false;

    DialogState state;
    state.instance = instance;
    state.owner = owner;
    state.preset = preset;
    state.widgetId = std::wstring(widgetId);
    state.rows.reserve(schema.size());
    for (auto& definition : schema) state.rows.push_back(Row{std::move(definition)});

    desktop::WidgetSettingsStore store;
    state.customOrigin = store.CustomParameters(state.widgetId);
    state.custom = state.customOrigin;

    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.hInstance = instance;
    windowClass.lpfnWndProc = DialogProc;
    windowClass.lpszClassName = kDialogClass;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    if (!RegisterClassExW(&windowClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

    // 高度:分组标题 + 字段行 + 自定义参数区 + 底部按钮。
    std::vector<desktop::WidgetSettingGroup> groups;
    for (const auto& row : state.rows) {
        if (std::find(groups.begin(), groups.end(), row.definition.group) == groups.end())
            groups.push_back(row.definition.group);
    }
    const int headerHeight = 26;
    const int rowHeight = 40;
    const int customHeight = 150;
    int bodyHeight = 0;
    for (const auto group : groups) {
        bodyHeight += headerHeight;
        for (const auto& row : state.rows) {
            if (row.definition.group == group) bodyHeight += rowHeight;
        }
    }
    const int width = S(owner, 18) * 2 + S(owner, 150) + S(owner, 250) + S(owner, 62) + S(owner, 16);
    const int height = S(owner, 16) + bodyHeight + customHeight + S(owner, 96);

    std::wstring title = L"组件设置 · ";
    title += NativePresetTitle(preset);

    const HWND window = CreateWindowExW(
        WS_EX_DLGMODALFRAME | WS_EX_TOPMOST, kDialogClass, title.c_str(),
        WS_POPUP | WS_CAPTION | WS_SYSMENU,
        CW_USEDEFAULT, CW_USEDEFAULT, width, height,
        owner, nullptr, instance, &state);
    if (!window) return false;
    ui::ApplyModernWindowChrome(window, ui::ResolveDarkModeActive());

    const HFONT font = reinterpret_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
    const int margin = S(window, 18);
    int top = S(window, 12);
    for (const auto group : groups) {
        CreateWindowExW(0, L"STATIC", desktop::WidgetSettingGroupLabel(group),
                        WS_CHILD | WS_VISIBLE | SS_LEFT | SS_OWNERDRAW,
                        margin, top, S(window, 220), S(window, headerHeight - 6),
                        window, nullptr, instance, nullptr);
        top += headerHeight;
        for (std::size_t i = 0; i < state.rows.size(); ++i) {
            if (state.rows[i].definition.group != group) continue;
            CreateRowControls(state, window, i, top, font);
            top += rowHeight;
        }
    }

    // 自定义参数区:一个列表 + 名称/值 + 添加/删除。
    const int customTop = top + S(window, 6);
    CreateWindowExW(0, L"STATIC", L"自定义参数", WS_CHILD | WS_VISIBLE | SS_LEFT,
                    margin, customTop, S(window, 200), S(window, 20),
                    window, nullptr, instance, nullptr);
    state.customList = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"LISTBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
        margin, customTop + S(window, 22), width - margin * 2, S(window, 62),
        window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kCustomListId)), instance, nullptr);
    state.customKey = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
        margin, customTop + S(window, 88), S(window, 160), S(window, 24),
        window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kCustomKeyId)), instance, nullptr);
    state.customValue = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
        margin + S(window, 166), customTop + S(window, 88), S(window, 220), S(window, 24),
        window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kCustomValueId)), instance, nullptr);
    const HWND customSet = CreateWindowExW(
        0, L"BUTTON", L"添加/更新", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        margin + S(window, 394), customTop + S(window, 87), S(window, 100), S(window, 26),
        window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kCustomSetId)), instance, nullptr);
    const HWND customRemove = CreateWindowExW(
        0, L"BUTTON", L"删除选中", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        margin + S(window, 500), customTop + S(window, 87), S(window, 100), S(window, 26),
        window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kCustomRemoveId)), instance, nullptr);
    state.customHint = CreateWindowExW(
        0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT,
        margin, customTop + S(window, 118), width - margin * 2, S(window, 20),
        window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kCustomHintId)), instance, nullptr);

    for (HWND control : {state.customList, state.customKey, state.customValue,
                         customSet, customRemove, state.customHint}) {
        if (control) SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    }
    RefreshCustomList(state);

    const int footerY = height - S(window, 50);
    const std::pair<int, const wchar_t*> buttons[] = {
        {IDOK, L"保存"},
        {IDCANCEL, L"取消"},
        {kRestoreId, L"恢复默认"},
    };
    int buttonX = margin;
    for (const auto& [id, label] : buttons) {
        const HWND button = CreateWindowExW(
            0, L"BUTTON", label,
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | (id == IDOK ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON),
            buttonX, footerY, S(window, 96), S(window, 30),
            window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance, nullptr);
        if (button) SendMessageW(button, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        buttonX += S(window, 104);
    }

    CenterOver(window, owner);
    EnableWindow(owner, FALSE);
    ShowWindow(window, SW_SHOW);
    SetForegroundWindow(window);

    MSG message{};
    while (!state.done && GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(window, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    if (state.window && IsWindow(state.window)) DestroyWindow(state.window);
    EnableWindow(owner, TRUE);
    SetActiveWindow(owner);
    if (status) *status = state.changed ? L"设置已保存" : L"没有改动";
    return state.changed;
}

} // namespace whaledesk::wallpaper
