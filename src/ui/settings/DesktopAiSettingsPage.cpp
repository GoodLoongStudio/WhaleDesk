#include "DesktopAiProfileStore.h"
#include "whaledesk/DesktopAiSettingsPage.h"
#include "whaledesk/ApiProfileNotifications.h"
#include "whaledesk/ApiUrlSecretPolicy.h"
#include "whaledesk/AppPaths.h"
#include "whaledesk/L3Agent.h"
#include "whaledesk/NativeUiScale.h"

#include <commctrl.h>
#include <shlobj.h>
#include <wincred.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <filesystem>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;

namespace whaledesk::wallpaper {
namespace {
using namespace whaledesk::wallpaper::settings_detail;

using whaledesk::api_url::UrlCarriesSecret;

constexpr wchar_t kPageClass[] = L"WhaleDesK.Native.ApiConfigurationCenter";
constexpr wchar_t kStateProperty[] = L"WhaleDesK.ApiConfigurationCenter.State";
constexpr UINT_PTR kParentSubclassId = 0x54444150; // TDAP
constexpr int kFirstNavId = 6110;
constexpr int kAiNavId = 6116;

constexpr int kProfileListId = 7300;
constexpr int kNameId = 7301;
constexpr int kTypeId = 7302;
constexpr int kApiUrlId = 7303;
constexpr int kApiKeyId = 7304;
constexpr int kModelId = 7305;
constexpr int kImageBaseUrlId = 7306;
constexpr int kImageModelId = 7307;
constexpr int kImageApiKeyId = 7308;
constexpr int kNewId = 7312;
constexpr int kTestId = 7313;
constexpr int kSaveId = 7314;
constexpr int kDeleteId = 7315;
constexpr int kRevealId = 7316;
constexpr int kCopyId = 7317;
constexpr int kProbeModelsId = 7319;
constexpr wchar_t kStoredKeyMask[] = L"************************";

HMENU ControlId(int id) {
    return reinterpret_cast<HMENU>(static_cast<INT_PTR>(id));
}

std::wstring WindowText(HWND window) {
    if (!window) return {};
    const int length = GetWindowTextLengthW(window);
    if (length <= 0) return {};
    std::wstring value(static_cast<std::size_t>(length) + 1, L'\0');
    GetWindowTextW(window, value.data(), length + 1);
    value.resize(static_cast<std::size_t>(length));
    return value;
}

void FillSolid(HDC dc, const RECT& rect, COLORREF color) {
    HBRUSH brush = CreateSolidBrush(color);
    FillRect(dc, &rect, brush);
    DeleteObject(brush);
}

void RoundFill(HDC dc, const RECT& rect, int radius, COLORREF color, COLORREF border = CLR_INVALID) {
    HBRUSH brush = CreateSolidBrush(color);
    HPEN pen = CreatePen(border == CLR_INVALID ? PS_NULL : PS_SOLID, 1,
                         border == CLR_INVALID ? color : border);
    HGDIOBJ oldBrush = SelectObject(dc, brush);
    HGDIOBJ oldPen = SelectObject(dc, pen);
    RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, radius, radius);
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBrush);
    DeleteObject(pen);
    DeleteObject(brush);
}

void DrawTextSimple(HDC dc, HFONT font, COLORREF color, const std::wstring& text, RECT rect,
                    UINT flags = DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS) {
    HGDIOBJ old = font ? SelectObject(dc, font) : nullptr;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, text.c_str(), -1, &rect, flags | DT_NOPREFIX);
    if (old) SelectObject(dc, old);
}

struct PageState {
    HWND parent{};
    HWND panel{};
    HWND profileList{};
    HWND name{};
    HWND serviceType{};
    HWND apiUrl{};
    HWND apiKey{};
    HWND model{};
    HWND imageBaseUrl{};
    HWND imageModel{};
    HWND imageApiKey{};
    HWND addButton{};
    HWND testButton{};
    HWND saveButton{};
    HWND deleteButton{};
    HWND revealButton{};
    HWND copyButton{};
    HWND probeModelsButton{};

    HFONT titleFont{};
    HFONT headingFont{};
    HFONT bodyFont{};
    HFONT smallFont{};
    HBRUSH editBrush{};

    ApiProfileStore store;
    std::vector<ApiProfile> profiles;
    std::size_t selected{};
    bool revealingKey{};
    bool statusOk{true};
    std::wstring statusMessage{L"鏂板涓€涓?API 閰嶇疆锛屾垨浠庡乏渚ч€夋嫨宸叉湁閰嶇疆銆?};
    std::vector<std::wstring> probedModels;
    std::wstring probedModelsProfileId;
    int scrollX{};
    int scrollY{};
    int contentWidth{};
    int contentHeight{};
    int viewportWidth{};
    int viewportHeight{};
    L3Agent agent;

    ~PageState() {
        if (panel && IsWindow(panel)) DestroyWindow(panel);
        for (HFONT font : {titleFont, headingFont, bodyFont, smallFont}) {
            if (font) DeleteObject(font);
        }
        if (editBrush) DeleteObject(editBrush);
    }

    int S(int px) const {
        const UINT dpi = parent ? GetDpiForWindow(parent) : USER_DEFAULT_SCREEN_DPI;
        return MulDiv(px, static_cast<int>(dpi ? dpi : USER_DEFAULT_SCREEN_DPI), USER_DEFAULT_SCREEN_DPI);
    }

    HFONT MakeFont(int px, int weight) const {
        return ui::CreateUiFont(parent, px, weight);
    }

    void RebuildFonts() {
        for (HFONT* font : {&titleFont, &headingFont, &bodyFont, &smallFont}) {
            if (*font) { DeleteObject(*font); *font = nullptr; }
        }
        titleFont = MakeFont(26, FW_SEMIBOLD);
        headingFont = MakeFont(15, FW_SEMIBOLD);
        bodyFont = MakeFont(13, FW_NORMAL);
        smallFont = MakeFont(11, FW_NORMAL);
        for (HWND control : {profileList, name, serviceType, apiUrl, apiKey, model, imageBaseUrl,
                             imageModel, imageApiKey, addButton, testButton, saveButton,
                             deleteButton, revealButton, copyButton, probeModelsButton}) {
            if (control) SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(bodyFont), TRUE);
        }
        if (profileList) SendMessageW(profileList, LB_SETITEMHEIGHT, 0, S(72));
    }

    bool HasSelection() const {
        return !profiles.empty() && selected < profiles.size();
    }

    ApiProfile& Current() { return profiles[selected]; }
    const ApiProfile& Current() const { return profiles[selected]; }

    bool ProfileConfigured(const ApiProfile& profile) const {
        if (profile.baseUrl.empty() || profile.model.empty()) return false;
        return !profile.NeedsKey() || store.HasKey(profile);
    }

    void SetStatus(std::wstring text, bool ok) {
        statusMessage = std::move(text);
        statusOk = ok;
        InvalidateRect(panel, nullptr, FALSE);
    }

    static bool SameText(std::wstring_view a, std::wstring_view b) {
        return _wcsicmp(std::wstring(a).c_str(), std::wstring(b).c_str()) == 0;
    }

    void PopulateModelChoices(const std::vector<std::wstring>& choices,
                              std::wstring preferred = {}) {
        if (!model) return;
        preferred = Trim(std::move(preferred));
        if (preferred.empty()) preferred = Trim(WindowText(model));

        std::vector<std::wstring> unique;
        unique.reserve(choices.size() + 1);
        auto addUnique = [&](std::wstring value) {
            value = Trim(std::move(value));
            if (value.empty()) return;
            if (std::any_of(unique.begin(), unique.end(), [&](const std::wstring& item) {
                    return SameText(item, value);
                })) return;
            unique.push_back(std::move(value));
        };

        // Keep a manually entered/saved model visible even when the provider did not
        // include it in the latest /models response.
        addUnique(preferred);
        for (const auto& item : choices) addUnique(item);

        SendMessageW(model, CB_RESETCONTENT, 0, 0);
        for (const auto& item : unique)
            SendMessageW(model, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item.c_str()));

        if (!preferred.empty()) SetWindowTextW(model, preferred.c_str());
        else if (!unique.empty()) SetWindowTextW(model, unique.front().c_str());
    }

    void RestoreModelChoices(const ApiProfile& profile) {
        if (profile.id == probedModelsProfileId && !probedModels.empty())
            PopulateModelChoices(probedModels, profile.model);
        else
            PopulateModelChoices({}, profile.model);
    }

    int MaxScrollX() const noexcept {
        return std::max(0, contentWidth - viewportWidth);
    }

    int MaxScrollY() const noexcept {
        return std::max(0, contentHeight - viewportHeight);
    }

    void UpdateScrollMetrics() {
        if (!panel) return;

        // Scrollbars change the client rect when they appear/disappear, so run the
        // calculation twice to let the viewport settle without leaving a stale range.
        for (int pass = 0; pass < 2; ++pass) {
            RECT area{};
            GetClientRect(panel, &area);
            viewportWidth = std::max(1, static_cast<int>(area.right - area.left));
            viewportHeight = std::max(1, static_cast<int>(area.bottom - area.top));

            // Prefer responsive layout first. Only expose scrollbars after reaching
            // the minimum canvas that keeps labels, controls and actions usable.
            contentWidth = std::max(viewportWidth, S(900));
            contentHeight = std::max(viewportHeight, S(760));
            scrollX = std::clamp(scrollX, 0, MaxScrollX());
            scrollY = std::clamp(scrollY, 0, MaxScrollY());

            SCROLLINFO horizontal{};
            horizontal.cbSize = sizeof(horizontal);
            horizontal.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
            horizontal.nMin = 0;
            horizontal.nMax = std::max(0, contentWidth - 1);
            horizontal.nPage = static_cast<UINT>(viewportWidth);
            horizontal.nPos = scrollX;
            SetScrollInfo(panel, SB_HORZ, &horizontal, TRUE);

            SCROLLINFO vertical{};
            vertical.cbSize = sizeof(vertical);
            vertical.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
            vertical.nMin = 0;
            vertical.nMax = std::max(0, contentHeight - 1);
            vertical.nPage = static_cast<UINT>(viewportHeight);
            vertical.nPos = scrollY;
            SetScrollInfo(panel, SB_VERT, &vertical, TRUE);
        }
    }

    void SetScrollPosition(int x, int y) {
        const int nextX = std::clamp(x, 0, MaxScrollX());
        const int nextY = std::clamp(y, 0, MaxScrollY());
        if (nextX == scrollX && nextY == scrollY) return;
        scrollX = nextX;
        scrollY = nextY;
        Layout();
    }

    void HandleScroll(int bar, int code) {
        SCROLLINFO info{};
        info.cbSize = sizeof(info);
        info.fMask = SIF_ALL;
        if (!GetScrollInfo(panel, bar, &info)) return;

        int position = bar == SB_VERT ? scrollY : scrollX;
        const int line = S(48);
        const int page = std::max(line, static_cast<int>(info.nPage) - line);
        switch (code) {
        case SB_LINEUP: position -= line; break;
        case SB_LINEDOWN: position += line; break;
        case SB_PAGEUP: position -= page; break;
        case SB_PAGEDOWN: position += page; break;
        case SB_THUMBPOSITION:
        case SB_THUMBTRACK: position = info.nTrackPos; break;
        case SB_TOP: position = 0; break;
        case SB_BOTTOM:
            position = bar == SB_VERT ? MaxScrollY() : MaxScrollX();
            break;
        default: return;
        }
        if (bar == SB_VERT) SetScrollPosition(scrollX, position);
        else SetScrollPosition(position, scrollY);
    }

    void HandleMouseWheel(short delta, bool horizontal, bool naturalHorizontal = false) {
        if (delta == 0) return;
        const int notches = delta / WHEEL_DELTA;
        if (notches == 0) return;
        const int notchCount = notches > 0 ? notches : -notches;
        const int amount = std::max(S(48), S(72) * notchCount);
        if (horizontal) {
            // WM_MOUSEHWHEEL positive means scroll right. Shift + vertical wheel keeps
            // the familiar positive=left/up convention.
            const int direction = naturalHorizontal ? notches : -notches;
            SetScrollPosition(scrollX + (direction > 0 ? amount : -amount), scrollY);
        } else {
            SetScrollPosition(scrollX, scrollY + (notches > 0 ? -amount : amount));
        }
    }

    void EnableForm(bool enabled) {
        for (HWND control : {name, serviceType, apiUrl, apiKey, model, imageBaseUrl, imageModel, imageApiKey,
                             testButton, saveButton, deleteButton,
                             revealButton, copyButton, probeModelsButton}) {
            if (control) EnableWindow(control, enabled ? TRUE : FALSE);
        }
    }

    void RebuildList() {
        SendMessageW(profileList, LB_RESETCONTENT, 0, 0);
        for (std::size_t i = 0; i < profiles.size(); ++i) {
            const LRESULT index = SendMessageW(profileList, LB_ADDSTRING, 0, static_cast<LPARAM>(i));
            if (index != LB_ERR)
                SendMessageW(profileList, LB_SETITEMDATA, static_cast<WPARAM>(index), static_cast<LPARAM>(i));
        }
        if (HasSelection()) SendMessageW(profileList, LB_SETCURSEL, selected, 0);
        InvalidateRect(profileList, nullptr, FALSE);
        InvalidateRect(panel, nullptr, FALSE);
    }

    void LoadProfiles() {
        const std::wstring preferred = HasSelection() ? Current().id : L"";
        profiles = store.Load();
        if (profiles.empty()) {
            selected = 0;
            probedModels.clear();
            probedModelsProfileId.clear();
            RebuildList();
            EnableForm(false);
            SetWindowTextW(name, L"");
            SetWindowTextW(apiUrl, L"");
            SetWindowTextW(apiKey, L"");
            SetWindowTextW(model, L"");
            SetWindowTextW(imageBaseUrl, L"");
            SetWindowTextW(imageModel, L"");
            SetWindowTextW(imageApiKey, L"");
            SetStatus(L"杩樻病鏈?API 閰嶇疆锛岀偣鍑烩€滄柊澧為厤缃€濆紑濮嬨€?, true);
            return;
        }

        auto it = std::find_if(profiles.begin(), profiles.end(), [&](const ApiProfile& p) {
            return !preferred.empty() && _wcsicmp(p.id.c_str(), preferred.c_str()) == 0;
        });
        if (it == profiles.end()) {
            it = std::find_if(profiles.begin(), profiles.end(), [](const ApiProfile& p) { return p.isDefault; });
        }
        selected = it == profiles.end() ? 0 : static_cast<std::size_t>(std::distance(profiles.begin(), it));
        RebuildList();
        LoadForm();
    }

    void LoadForm() {
        if (!HasSelection()) { EnableForm(false); return; }
        EnableForm(true);
        const auto& profile = Current();
        SetWindowTextW(name, profile.name.c_str());
        SetWindowTextW(apiUrl, profile.baseUrl.c_str());
        RestoreModelChoices(profile);
        SetWindowTextW(imageBaseUrl, profile.imageBaseUrl.c_str());
        SetWindowTextW(imageModel, profile.imageModel.c_str());
        const std::wstring storedImageKey = store.ImageKey(profile);
        SetWindowTextW(imageApiKey, storedImageKey.empty() ? L"" : kStoredKeyMask);

        SendMessageW(serviceType, CB_SETCURSEL, 0, 0);
        const int count = static_cast<int>(SendMessageW(serviceType, CB_GETCOUNT, 0, 0));
        for (int i = 0; i < count; ++i) {
            wchar_t buffer[256]{};
            SendMessageW(serviceType, CB_GETLBTEXT, i, reinterpret_cast<LPARAM>(buffer));
            if (_wcsicmp(buffer, profile.serviceType.c_str()) == 0) {
                SendMessageW(serviceType, CB_SETCURSEL, i, 0);
                break;
            }
        }

        revealingKey = false;
        SendMessageW(apiKey, EM_SETPASSWORDCHAR, L'鈼?, 0);
        const std::wstring stored = store.Key(profile);
        SetWindowTextW(apiKey, stored.empty() ? L"" : kStoredKeyMask);
        if (!stored.empty() && !HeaderSafeSecret(stored)) {
            SetStatus(L"杩欎釜閰嶇疆鐨?API Key 鏉ヨ嚜鏃х増鏈笖鏍煎紡寮傚父锛岃閲嶆柊绮樿创 API Key 鍚庝繚瀛樸€?, false);
        } else {
            const auto firstConfigured = std::find_if(
                profiles.begin(), profiles.end(), [&](const ApiProfile& item) {
                    return ProfileConfigured(item);
                });
            const bool fallbackDefault =
                firstConfigured != profiles.end() &&
                static_cast<std::size_t>(std::distance(profiles.begin(), firstConfigured)) == selected;
            SetStatus(fallbackDefault ? L"榛樿 API锛堝垪琛ㄤ腑鐨勭涓€涓凡閰嶇疆椤癸級" :
                      (profile.lastMessage.empty() ? L"閰嶇疆宸插姞杞姐€? : profile.lastMessage),
                      profile.lastMessage.empty() || profile.lastOk);
        }
    }

    ApiProfile FormProfile() const {
        ApiProfile profile = Current();
        profile.name = Trim(WindowText(name));
        profile.baseUrl = Trim(WindowText(apiUrl));
        profile.model = Trim(WindowText(model));
        profile.imageBaseUrl = Trim(WindowText(imageBaseUrl));
        profile.imageModel = Trim(WindowText(imageModel));
        const int typeIndex = static_cast<int>(SendMessageW(serviceType, CB_GETCURSEL, 0, 0));
        if (typeIndex != CB_ERR) {
            wchar_t buffer[256]{};
            SendMessageW(serviceType, CB_GETLBTEXT, typeIndex, reinterpret_cast<LPARAM>(buffer));
            profile.serviceType = buffer;
        }
        return profile;
    }

    std::wstring FormKey() const {
        const std::wstring value = WindowText(apiKey);
        if (value.empty() || value == kStoredKeyMask) return store.Key(Current());
        return Trim(value);
    }

    bool ValidateDraft(ApiProfile& profile, std::wstring& key) {
        if (profile.name.empty()) profile.name = L"API 閰嶇疆";
        const bool duplicateName = std::any_of(
            profiles.begin(), profiles.end(), [&](const ApiProfile& item) {
                return _wcsicmp(item.id.c_str(), profile.id.c_str()) != 0 &&
                       _wcsicmp(item.name.c_str(), profile.name.c_str()) == 0;
            });
        if (duplicateName) {
            SetStatus(L"閰嶇疆鍚嶇О涓嶈兘閲嶅锛汚I 绐楀彛浼氭寜杩欎釜鍚嶇О閫夋嫨 API銆?, false);
            SetFocus(name);
            return false;
        }
        if (profile.baseUrl.empty()) {
            SetStatus(L"璇疯緭鍏?Base URL銆?, false);
            SetFocus(apiUrl);
            return false;
        }
        if (profile.model.empty()) {
            SetStatus(L"璇疯緭鍏?Model锛屾垨鐐瑰嚮鈥滄帰娴嬫ā鍨嬧€濄€?, false);
            SetFocus(model);
            return false;
        }
        key = FormKey();
        if (profile.NeedsKey() && key.empty()) {
            SetStatus(L"璇疯緭鍏?API Key銆?, false);
            SetFocus(apiKey);
            return false;
        }
        if (!key.empty() && !HeaderSafeSecret(key)) {
            SetStatus(L"API Key 鍖呭惈闈?HTTP Header 瀹夊叏瀛楃锛岃閲嶆柊绮樿创姝ｇ‘鐨?Key銆?, false);
            SetFocus(apiKey);
            return false;
        }
        if (UrlCarriesSecret(profile.baseUrl)) {
            SetStatus(L"Base URL 閲屽惈鐤戜技瀵嗛挜鍙傛暟锛汯ey 璇峰～鍒?API Key 瀛楁锛屼笉瑕佸啓鍦ㄥ湴鍧€閲屻€?, false);
            SetFocus(apiUrl);
            return false;
        }
        if (UrlCarriesSecret(profile.imageBaseUrl)) {
            SetStatus(L"Image Base URL 閲屽惈鐤戜技瀵嗛挜鍙傛暟锛涜濉啓鍒?Image API Key 瀛楁銆?, false);
            SetFocus(imageBaseUrl);
            return false;
        }
        return true;
    }

    bool SaveCurrent(bool quiet = false) {
        if (!HasSelection()) return false;
        ApiProfile profile = FormProfile();
        std::wstring key;
        if (!ValidateDraft(profile, key)) return false;

        const std::wstring field = Trim(WindowText(apiKey));
        if (!field.empty() && field != kStoredKeyMask) {
            if (!store.SaveKey(profile, field)) {
                SetStatus(L"API Key 淇濆瓨鍒?Windows Credential Manager 澶辫触锛學in32=" +
                          std::to_wstring(GetLastError()) + L"銆?, false);
                return false;
            }
        }

        const std::wstring imageField = Trim(WindowText(imageApiKey));
        if (!imageField.empty() && imageField != kStoredKeyMask) {
            if (!HeaderSafeSecret(imageField) || !store.SaveImageKey(profile, imageField)) {
                SetStatus(L"Image API Key 淇濆瓨澶辫触鎴栧寘鍚潪娉?HTTP Header 瀛楃銆?, false);
                return false;
            }
        } else if (imageField.empty()) {
            store.SaveImageKey(profile, L"");
        }

        // default=1 belonged to the previous global-default model. Keep the INI
        // field only for backward compatibility, but new saves clear it: runtime fallback
        // is now simply the first configured profile in this list.
        profile.isDefault = false;
        profiles[selected] = profile;
        store.Save(profile);
        agent.ReloadConfig();
        api_profile_notifications::NotifyRuntimeConsumers();
        LoadForm();
        if (!quiet) SetStatus(L"閰嶇疆宸蹭繚瀛樸€傛柊 AI 绐楀彛榛樿浣跨敤鍒楄〃涓殑绗竴涓凡閰嶇疆 API銆?, true);
        return true;
    }

    void SelectListItem() {
        const LRESULT index = SendMessageW(profileList, LB_GETCURSEL, 0, 0);
        if (index == LB_ERR) return;
        const LRESULT data = SendMessageW(profileList, LB_GETITEMDATA, static_cast<WPARAM>(index), 0);
        if (data == LB_ERR || data < 0 || static_cast<std::size_t>(data) >= profiles.size()) return;
        const std::size_t next = static_cast<std::size_t>(data);
        if (next != selected) {
            probedModels.clear();
            probedModelsProfileId.clear();
        }
        selected = next;
        LoadForm();
        InvalidateRect(panel, nullptr, FALSE);
    }

    void NewProfile() {
        ApiProfile profile;
        profile.id = L"custom-" + std::to_wstring(GetTickCount64());
        std::wstring baseName = L"鏂?API 閰嶇疆";
        profile.name = baseName;
        for (int suffix = 2;; ++suffix) {
            const bool used = std::any_of(profiles.begin(), profiles.end(), [&](const ApiProfile& item) {
                return _wcsicmp(item.name.c_str(), profile.name.c_str()) == 0;
            });
            if (!used) break;
            profile.name = baseName + L" " + std::to_wstring(suffix);
        }
        profile.lastMessage = L"濉啓 Base URL銆丄PI Key锛岀劧鍚庢帰娴嬫垨濉啓 Model銆?;
        profiles.push_back(std::move(profile));
        selected = profiles.size() - 1;
        probedModels.clear();
        probedModelsProfileId.clear();
        RebuildList();
        LoadForm();
        SetFocus(name);
    }

    void ProbeModels() {
        if (!HasSelection()) return;
        ApiProfile profile = FormProfile();
        const std::wstring key = FormKey();
        if (profile.baseUrl.empty()) {
            SetStatus(L"璇峰厛濉啓 Base URL銆?, false);
            SetFocus(apiUrl);
            return;
        }
        if (profile.NeedsKey() && key.empty()) {
            SetStatus(L"璇峰厛濉啓 API Key銆?, false);
            SetFocus(apiKey);
            return;
        }
        if (!key.empty() && !HeaderSafeSecret(key)) {
            SetStatus(L"API Key 鏍煎紡寮傚父锛岃閲嶆柊绮樿创姝ｇ‘鐨?Key銆?, false);
            SetFocus(apiKey);
            return;
        }

        EnableWindow(probeModelsButton, FALSE);
        SetStatus(L"姝ｅ湪鎺㈡祴鍙敤妯″瀷鈥?, true);
        UpdateWindow(panel);
        const ModelProbeResult probe = agent.ProbeModels(profile.baseUrl, key, false);
        EnableWindow(probeModelsButton, TRUE);

        if (!probe.ok) {
            SetStatus(probe.message.empty() ? L"妯″瀷鎺㈡祴澶辫触锛岃妫€鏌ュ湴鍧€銆佸瘑閽ュ拰缃戠粶銆? : probe.message, false);
            return;
        }

        std::wstring selectedModel = Trim(WindowText(model));
        if (selectedModel.empty()) selectedModel = Trim(probe.recommendedModel);
        if (selectedModel.empty() && !probe.models.empty()) selectedModel = Trim(probe.models.front());
        if (selectedModel.empty() && probe.models.empty()) {
            SetStatus(L"杩炴帴鎴愬姛锛屼絾鏈嶅姟娌℃湁杩斿洖妯″瀷鍒楄〃锛汳odel 鍙互鎵嬪姩濉啓銆?, true);
            return;
        }

        probedModels = probe.models;
        if (probedModels.empty() && !probe.recommendedModel.empty())
            probedModels.push_back(probe.recommendedModel);
        probedModelsProfileId = Current().id;
        PopulateModelChoices(probedModels, selectedModel);
        SendMessageW(model, CB_SHOWDROPDOWN, TRUE, 0);
        SetFocus(model);
        const std::size_t count = probedModels.size();
        SetStatus(L"鎺㈡祴鍒?" + std::to_wstring(count) +
                  L" 涓ā鍨嬶紝璇蜂粠 Model 涓嬫媺妗嗛€夋嫨锛涗篃鍙互鐩存帴杈撳叆鑷畾涔夋ā鍨嬨€?, true);
    }

    void TestConnection() {
        if (!HasSelection()) return;
        ApiProfile profile = FormProfile();
        std::wstring key = FormKey();
        if (profile.baseUrl.empty()) {
            SetStatus(L"璇峰厛濉啓 Base URL銆?, false);
            return;
        }
        if (profile.NeedsKey() && key.empty()) {
            SetStatus(L"璇峰厛濉啓 API Key銆?, false);
            return;
        }
        if (!key.empty() && !HeaderSafeSecret(key)) {
            SetStatus(L"API Key 鏍煎紡寮傚父锛岃閲嶆柊绮樿创姝ｇ‘鐨?Key銆?, false);
            return;
        }

        EnableWindow(testButton, FALSE);
        SetStatus(L"姝ｅ湪娴嬭瘯杩炴帴鈥?, true);
        UpdateWindow(panel);
        const ModelProbeResult probe = agent.ProbeModels(profile.baseUrl, key, false);
        EnableWindow(testButton, TRUE);

        profile.lastOk = probe.ok;
        profile.lastMessage = probe.ok ? L"杩炴帴姝ｅ父" :
            (probe.message.empty() ? L"杩炴帴娴嬭瘯澶辫触銆? : probe.message);
        if (probe.ok) {
            if (profile.model.empty()) {
                profile.model = probe.recommendedModel;
                if (profile.model.empty() && !probe.models.empty()) profile.model = probe.models.front();
            }
            if (!probe.models.empty() || !probe.recommendedModel.empty()) {
                probedModels = probe.models;
                if (probedModels.empty() && !probe.recommendedModel.empty())
                    probedModels.push_back(probe.recommendedModel);
                probedModelsProfileId = Current().id;
                PopulateModelChoices(probedModels, profile.model);
            }
        }
        profiles[selected].lastOk = profile.lastOk;
        profiles[selected].lastMessage = profile.lastMessage;
        store.Save(profiles[selected]);
        SetStatus(profile.lastMessage, probe.ok);
        InvalidateRect(profileList, nullptr, FALSE);
    }

    void DeleteProfile() {
        if (!HasSelection()) return;
        const ApiProfile removing = Current();
        store.Remove(removing);
        profiles.erase(profiles.begin() + static_cast<std::ptrdiff_t>(selected));
        agent.ReloadConfig();
        api_profile_notifications::NotifyRuntimeConsumers();
        if (profiles.empty()) {
            selected = 0;
            RebuildList();
            EnableForm(false);
            SetStatus(L"閰嶇疆宸插垹闄ゃ€?, true);
            return;
        }
        if (selected >= profiles.size()) selected = profiles.size() - 1;
        RebuildList();
        LoadForm();
        SetStatus(L"閰嶇疆宸插垹闄ゃ€傛柊 AI 绐楀彛浼氱户缁娇鐢ㄥ垪琛ㄤ腑鐨勭涓€涓凡閰嶇疆 API銆?, true);
    }

    void ToggleReveal() {
        if (!HasSelection()) return;
        const std::wstring stored = store.Key(Current());
        if (WindowText(apiKey) == kStoredKeyMask && !stored.empty()) SetWindowTextW(apiKey, stored.c_str());
        revealingKey = !revealingKey;
        SendMessageW(apiKey, EM_SETPASSWORDCHAR, revealingKey ? 0 : L'鈼?, 0);
        InvalidateRect(apiKey, nullptr, TRUE);
    }

    void CopyKey() {
        if (!HasSelection()) return;
        const std::wstring key = FormKey();
        if (key.empty()) {
            SetStatus(L"褰撳墠閰嶇疆娌℃湁 API Key銆?, false);
            return;
        }
        if (!OpenClipboard(panel)) return;
        EmptyClipboard();
        const SIZE_T bytes = (key.size() + 1) * sizeof(wchar_t);
        HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (memory) {
            void* target = GlobalLock(memory);
            if (target) {
                memcpy(target, key.c_str(), bytes);
                GlobalUnlock(memory);
                SetClipboardData(CF_UNICODETEXT, memory);
                memory = nullptr;
            }
        }
        if (memory) GlobalFree(memory);
        CloseClipboard();
        SetStatus(L"API Key 宸插鍒躲€?, true);
    }

    void Layout() {
        if (!parent || !panel) return;
        RECT client{};
        GetClientRect(parent, &client);
        const int sidebar = S(208);
        const int top = S(58);
        SetWindowPos(panel, nullptr, sidebar, top,
                     std::max(1, static_cast<int>(client.right) - sidebar),
                     std::max(1, static_cast<int>(client.bottom) - top),
                     SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOREDRAW);

        UpdateScrollMetrics();
        const int width = std::max(1, contentWidth);
        const int height = std::max(1, contentHeight);
        const int margin = std::max(S(18), width / 40);
        const int contentW = std::max(S(560), width - margin * 2);
        const int headerH = S(82);
        const int bodyTop = margin + headerH;
        const int bodyH = std::max(S(554), height - bodyTop - margin);
        const int gap = S(16);
        const int leftW = std::clamp(contentW * 38 / 100, S(300), S(430));
        const int rightX = margin + leftW + gap;
        const int rightW = std::max(S(360), contentW - leftW - gap);

        auto place = [&](HWND hwnd, int x, int y, int w, int h) {
            if (!hwnd) return;
            SetWindowPos(hwnd, nullptr, x - scrollX, y - scrollY,
                         std::max(1, w), std::max(1, h),
                         SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOREDRAW);
        };

        place(addButton, margin + contentW - S(150), margin + S(4), S(150), S(42));
        place(profileList, margin + S(14), bodyTop + S(52), leftW - S(28), bodyH - S(70));

        const int labelW = S(112);
        const int fieldX = rightX + S(18) + labelW;
        const int fieldW = rightW - S(36) - labelW;
        const int rowH = S(36);
        const int rowGap = S(18);
        int y = bodyTop + S(58);
        place(name, fieldX, y, fieldW, rowH); y += rowH + rowGap;
        place(serviceType, fieldX, y, fieldW, S(180)); y += rowH + rowGap;
        place(apiUrl, fieldX, y, fieldW, rowH); y += rowH + rowGap;
        place(apiKey, fieldX, y, std::max(S(120), fieldW - S(90)), rowH);
        place(revealButton, fieldX + fieldW - S(84), y, S(36), rowH);
        place(copyButton, fieldX + fieldW - S(44), y, S(44), rowH); y += rowH + rowGap;
        const int probeW = S(104);
        const int modelGap = S(8);
        place(model, fieldX, y, std::max(S(120), fieldW - probeW - modelGap), S(280));
        place(probeModelsButton, fieldX + fieldW - probeW, y, probeW, rowH); y += rowH + rowGap;
        place(imageBaseUrl, fieldX, y, fieldW, rowH); y += rowH + rowGap;
        place(imageModel, fieldX, y, fieldW, rowH); y += rowH + rowGap;
        place(imageApiKey, fieldX, y, fieldW, rowH);

        const int actionY = bodyTop + bodyH - S(66);
        int actionX = rightX + S(18);
        place(testButton, actionX, actionY, S(112), S(40)); actionX += S(120);
        place(saveButton, actionX, actionY, S(126), S(40));
        place(deleteButton, rightX + rightW - S(112), actionY, S(94), S(40));

        RedrawWindow(panel, nullptr, nullptr,
                     RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_ERASE);
    }

    void DrawActionButton(const DRAWITEMSTRUCT& draw) {
        RECT rect = draw.rcItem;
        InflateRect(&rect, -S(1), -S(1));
        const int id = static_cast<int>(draw.CtlID);
        const bool pressed = (draw.itemState & ODS_SELECTED) != 0;
        const bool disabled = (draw.itemState & ODS_DISABLED) != 0;
        COLORREF background = RGB(249, 252, 255);
        COLORREF border = RGB(199, 216, 240);
        COLORREF textColor = RGB(45, 92, 166);

        if (id == kNewId || id == kSaveId) {
            background = pressed ? RGB(31, 102, 226) : RGB(43, 118, 246);
            border = background;
            textColor = RGB(255, 255, 255);
        } else if (id == kDeleteId) {
            background = pressed ? RGB(255, 241, 242) : RGB(253, 254, 255);
            border = RGB(247, 205, 209);
            textColor = RGB(224, 52, 61);
        } else if (id == kRevealId || id == kCopyId || id == kProbeModelsId) {
            background = pressed ? RGB(235, 243, 255) : RGB(248, 251, 255);
            border = RGB(220, 231, 246);
            textColor = RGB(57, 88, 139);
        }
        if (disabled) {
            background = RGB(242, 245, 249);
            border = RGB(225, 231, 239);
            textColor = RGB(151, 164, 184);
        }

        RoundFill(draw.hDC, rect, S(10), background, border);
        DrawTextSimple(draw.hDC, bodyFont, textColor, WindowText(draw.hwndItem), rect,
                       DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        // These buttons are owner-drawn, so nothing paints a focus cue on their behalf.
        // Everything on this page is WS_TABSTOP and the dialog manager now walks it, so a
        // keyboard user tabs through a wall of custom-drawn buttons that only react to a
        // press -- with no way to tell which one is about to be activated by Enter. Same
        // idiom as the wallpaper library's owner-drawn nav and preset chips.
        if (draw.itemState & ODS_FOCUS) {
            RECT focus = rect;
            InflateRect(&focus, -S(3), -S(3));
            DrawFocusRect(draw.hDC, &focus);
        }
    }

    void DrawProfileItem(const DRAWITEMSTRUCT& draw) {
        if (draw.itemID == static_cast<UINT>(-1) || draw.itemData >= profiles.size()) return;
        RECT rect = draw.rcItem;
        InflateRect(&rect, -S(2), -S(4));
        const auto& profile = profiles[draw.itemData];
        const bool selectedItem = (draw.itemState & ODS_SELECTED) != 0;
        const bool configured = ProfileConfigured(profile);
        RoundFill(draw.hDC, rect, S(14), selectedItem ? RGB(239, 246, 255) : RGB(252, 253, 255),
                  selectedItem ? RGB(44, 116, 255) : RGB(225, 232, 242));

        RECT titleRect{rect.left + S(16), rect.top + S(8), rect.right - S(90), rect.top + S(34)};
        DrawTextSimple(draw.hDC, headingFont, RGB(24, 47, 86), profile.name, titleRect);
        std::wstring subtitle = profile.model.empty() ? profile.baseUrl : profile.model;
        if (subtitle.empty()) subtitle = L"鏈畬鎴愰厤缃?;
        RECT subRect{rect.left + S(16), rect.top + S(34), rect.right - S(16), rect.bottom - S(7)};
        DrawTextSimple(draw.hDC, smallFont, RGB(92, 112, 145), subtitle, subRect);

        const auto firstConfigured = std::find_if(
            profiles.begin(), profiles.end(), [&](const ApiProfile& item) {
                return ProfileConfigured(item);
            });
        const bool isFallbackDefault =
            firstConfigured != profiles.end() &&
            static_cast<std::size_t>(std::distance(profiles.begin(), firstConfigured)) == draw.itemData;
        if (isFallbackDefault) {
            RECT badge{rect.right - S(78), rect.top + S(16), rect.right - S(14), rect.top + S(42)};
            RoundFill(draw.hDC, badge, S(8), RGB(231, 240, 255));
            DrawTextSimple(draw.hDC, smallFont, RGB(49, 105, 220), L"榛樿", badge,
                           DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        } else if (configured) {
            RECT badge{rect.right - S(78), rect.top + S(16), rect.right - S(14), rect.top + S(42)};
            RoundFill(draw.hDC, badge, S(8), RGB(229, 249, 238));
            DrawTextSimple(draw.hDC, smallFont, RGB(28, 160, 92), L"宸查厤缃?, badge,
                           DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        // The list is a tab stop and the selected row is the item the dialog manager
        // moves with the arrows, so the cue goes on the row that owns focus -- without
        // it, keyboard navigation of the profile list is invisible even though the
        // selection state itself is drawn.
        if (draw.itemState & ODS_FOCUS) {
            RECT focus = rect;
            InflateRect(&focus, -S(1), -S(1));
            DrawFocusRect(draw.hDC, &focus);
        }
    }

    void Paint(HDC dc) {
        RECT client{};
        GetClientRect(panel, &client);
        FillSolid(dc, client, RGB(246, 250, 255));

        POINT oldOrigin{};
        SetViewportOrgEx(dc, -scrollX, -scrollY, &oldOrigin);
        const int width = std::max(static_cast<int>(client.right), contentWidth);
        const int height = std::max(static_cast<int>(client.bottom), contentHeight);
        const int margin = std::max(S(18), width / 40);
        const int contentW = std::max(S(560), width - margin * 2);
        const int headerH = S(82);
        const int bodyTop = margin + headerH;
        const int bodyH = std::max(S(554), height - bodyTop - margin);
        const int gap = S(16);
        const int leftW = std::clamp(contentW * 38 / 100, S(300), S(430));
        const int rightX = margin + leftW + gap;
        const int rightW = std::max(S(360), contentW - leftW - gap);

        RECT title{margin, margin - S(2), margin + contentW - S(160), margin + S(34)};
        DrawTextSimple(dc, titleFont, RGB(18, 39, 75), L"API 閰嶇疆涓績", title);
        RECT subtitle{margin, margin + S(34), margin + contentW - S(160), margin + S(60)};
        DrawTextSimple(dc, smallFont, RGB(91, 110, 142),
                       L"闆嗕腑绠＄悊澶氫釜 API锛涘悇 AI 绐楀彛鍙€夋嫨閰嶇疆鍚嶇О锛屾柊绐楀彛榛樿浣跨敤绗竴涓凡閰嶇疆 API", subtitle);

        RECT leftPanel{margin, bodyTop, margin + leftW, bodyTop + bodyH};
        RECT rightPanel{rightX, bodyTop, rightX + rightW, bodyTop + bodyH};
        RoundFill(dc, leftPanel, S(18), RGB(253, 254, 255), RGB(231, 237, 247));
        RoundFill(dc, rightPanel, S(18), RGB(253, 254, 255), RGB(231, 237, 247));

        RECT leftHeading{leftPanel.left + S(16), leftPanel.top + S(12), leftPanel.right - S(16), leftPanel.top + S(40)};
        DrawTextSimple(dc, headingFont, RGB(28, 49, 83), L"宸蹭繚瀛橀厤缃?, leftHeading);
        RECT rightHeading{rightPanel.left + S(18), rightPanel.top + S(12), rightPanel.right - S(18), rightPanel.top + S(40)};
        DrawTextSimple(dc, headingFont, RGB(28, 49, 83), L"鍩烘湰閰嶇疆", rightHeading);

        const int labelW = S(112);
        int y = bodyTop + S(58);
        for (const auto& label : {L"閰嶇疆鍚嶇О", L"鎺ュ彛绫诲瀷", L"Base URL", L"API Key", L"Model",
                                  L"Image Base URL", L"Image Model", L"Image API Key"}) {
            RECT labelRect{rightX + S(18), y, rightX + S(18) + labelW - S(10), y + S(36)};
            DrawTextSimple(dc, bodyFont, RGB(68, 88, 124), label, labelRect);
            y += S(54);
        }

        const int actionY = bodyTop + bodyH - S(66);
        RECT status{rightX + S(18), actionY - S(48), rightX + rightW - S(18), actionY - S(12)};
        RoundFill(dc, status, S(10), statusOk ? RGB(239, 251, 244) : RGB(255, 241, 242));
        DrawTextSimple(dc, smallFont, statusOk ? RGB(34, 161, 96) : RGB(210, 62, 68),
                       std::wstring(L"鈼? ") + statusMessage, status);

        if (profiles.empty()) {
            RECT empty{leftPanel.left + S(24), leftPanel.top + S(72), leftPanel.right - S(24), leftPanel.bottom - S(24)};
            DrawTextSimple(dc, bodyFont, RGB(117, 133, 158), L"杩樻病鏈夐厤缃甛n鐐瑰嚮鍙充笂瑙掆€滄柊澧為厤缃€濆紑濮?,
                           empty, DT_CENTER | DT_VCENTER | DT_WORDBREAK);
        }
        SetViewportOrgEx(dc, oldOrigin.x, oldOrigin.y, nullptr);
    }
};

PageState* StateFor(HWND parent) {
    return parent ? reinterpret_cast<PageState*>(GetPropW(parent, kStateProperty)) : nullptr;
}

LRESULT CALLBACK PageProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    PageState* state = reinterpret_cast<PageState*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        state = static_cast<PageState*>(create->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
    }
    if (!state) return DefWindowProcW(window, message, wParam, lParam);

    switch (message) {
    case WM_VSCROLL:
        state->HandleScroll(SB_VERT, LOWORD(wParam));
        return 0;
    case WM_HSCROLL:
        state->HandleScroll(SB_HORZ, LOWORD(wParam));
        return 0;
    case WM_MOUSEWHEEL: {
        const short delta = GET_WHEEL_DELTA_WPARAM(wParam);
        const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        state->HandleMouseWheel(delta, shift, false);
        return 0;
    }
    case WM_MOUSEHWHEEL:
        state->HandleMouseWheel(GET_WHEEL_DELTA_WPARAM(wParam), true, true);
        return 0;
    case WM_COMMAND: {
        const int id = LOWORD(wParam);
        const int code = HIWORD(wParam);
        if (id == kProfileListId && code == LBN_SELCHANGE) { state->SelectListItem(); return 0; }
        if (id == kModelId && code == CBN_SELCHANGE) {
            const int index = static_cast<int>(SendMessageW(state->model, CB_GETCURSEL, 0, 0));
            if (index != CB_ERR) {
                wchar_t value[512]{};
                SendMessageW(state->model, CB_GETLBTEXT, index, reinterpret_cast<LPARAM>(value));
                SetWindowTextW(state->model, value);
                state->SetStatus(std::wstring(L"宸查€夋嫨妯″瀷锛?) + value + L"銆傜偣鍑烩€滀繚瀛樷€濆悗鐢熸晥銆?, true);
            }
            return 0;
        }
        if (code == BN_CLICKED) {
            if (id == kNewId) { state->NewProfile(); return 0; }
            if (id == kProbeModelsId) { state->ProbeModels(); return 0; }
            if (id == kTestId) { state->TestConnection(); return 0; }
            if (id == kSaveId) { state->SaveCurrent(); return 0; }
            if (id == kDeleteId) { state->DeleteProfile(); return 0; }
            if (id == kRevealId) { state->ToggleReveal(); return 0; }
            if (id == kCopyId) { state->CopyKey(); return 0; }
        }
        break;
    }
    case WM_DRAWITEM: {
        const auto* draw = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
        if (draw && draw->CtlID == kProfileListId) {
            state->DrawProfileItem(*draw);
            return TRUE;
        }
        if (draw && draw->CtlType == ODT_BUTTON) {
            state->DrawActionButton(*draw);
            return TRUE;
        }
        break;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        state->Paint(dc);
        EndPaint(window, &paint);
        return 0;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX: {
        HDC dc = reinterpret_cast<HDC>(wParam);
        SetBkColor(dc, RGB(253, 254, 255));
        SetTextColor(dc, RGB(28, 49, 83));
        return reinterpret_cast<LRESULT>(state->editBrush);
    }
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

void DestroyState(HWND parent) {
    auto* state = StateFor(parent);
    if (!state) return;
    RemovePropW(parent, kStateProperty);
    delete state;
}

LRESULT CALLBACK ParentSubclass(HWND parent, UINT message, WPARAM wParam, LPARAM lParam,
                                UINT_PTR, DWORD_PTR) {
    if (message == WM_COMMAND && HIWORD(wParam) == BN_CLICKED) {
        const int id = LOWORD(wParam);
        if (id >= kFirstNavId && id < kAiNavId) HideDesktopAiSettingsPage(parent);
    }
    const LRESULT result = DefSubclassProc(parent, message, wParam, lParam);
    auto* state = StateFor(parent);
    if (state && message == WM_DPICHANGED) state->RebuildFonts();
    if (state && (message == WM_SIZE || message == WM_DPICHANGED || message == WM_SHOWWINDOW)) {
        state->Layout();
        if (state->panel && IsWindowVisible(state->panel))
            SetWindowPos(state->panel, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    if (message == WM_NCDESTROY) {
        RemoveWindowSubclass(parent, ParentSubclass, kParentSubclassId);
        DestroyState(parent);
    }
    return result;
}

bool CreatePage(PageState& state) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = PageProc;
    wc.lpszClassName = kPageClass;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

    state.editBrush = CreateSolidBrush(RGB(253, 254, 255));
    state.panel = CreateWindowExW(WS_EX_CONTROLPARENT | WS_EX_COMPOSITED, kPageClass, L"",
                                  WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS |
                                  WS_VSCROLL | WS_HSCROLL,
                                  0, 0, 10, 10, state.parent, nullptr, wc.hInstance, &state);
    if (!state.panel) return false;

    auto edit = [&](int id, DWORD extra = 0) {
        return CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                               WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | extra,
                               0, 0, 10, 10, state.panel, ControlId(id), wc.hInstance, nullptr);
    };
    auto button = [&](const wchar_t* text, int id) {
        return CreateWindowExW(0, L"BUTTON", text,
                               WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                               0, 0, 10, 10, state.panel, ControlId(id), wc.hInstance, nullptr);
    };

    state.addButton = button(L"锛?鏂板閰嶇疆", kNewId);
    state.profileList = CreateWindowExW(0, L"LISTBOX", L"",
                                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL |
                                        LBS_NOTIFY | LBS_OWNERDRAWFIXED | LBS_NOINTEGRALHEIGHT,
                                        0, 0, 10, 10, state.panel, ControlId(kProfileListId), wc.hInstance, nullptr);
    state.name = edit(kNameId);
    state.serviceType = CreateWindowExW(WS_EX_CLIENTEDGE, L"COMBOBOX", L"",
                                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
                                        0, 0, 10, 180, state.panel, ControlId(kTypeId), wc.hInstance, nullptr);
    for (const wchar_t* type : {L"OpenAI Compatible", L"Anthropic", L"Google Generative AI", L"Local / Custom"})
        SendMessageW(state.serviceType, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(type));
    state.apiUrl = edit(kApiUrlId);
    state.apiKey = edit(kApiKeyId, ES_PASSWORD);
    state.revealButton = button(L"鈼?, kRevealId);
    state.copyButton = button(L"澶嶅埗", kCopyId);
    state.model = CreateWindowExW(WS_EX_CLIENTEDGE, L"COMBOBOX", L"",
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWN |
                                  CBS_AUTOHSCROLL | WS_VSCROLL,
                                  0, 0, 10, 280, state.panel, ControlId(kModelId), wc.hInstance, nullptr);
    state.probeModelsButton = button(L"鎺㈡祴妯″瀷", kProbeModelsId);
    state.imageBaseUrl = edit(kImageBaseUrlId);
    state.imageModel = edit(kImageModelId);
    state.imageApiKey = edit(kImageApiKeyId, ES_PASSWORD);
    state.testButton = button(L"娴嬭瘯杩炴帴", kTestId);
    state.saveButton = button(L"淇濆瓨", kSaveId);
    state.deleteButton = button(L"鍒犻櫎", kDeleteId);

    if (!state.profileList || !state.name || !state.serviceType || !state.apiUrl || !state.apiKey ||
        !state.model || !state.imageBaseUrl || !state.imageModel || !state.imageApiKey || !state.addButton ||
        !state.testButton || !state.saveButton ||
        !state.deleteButton || !state.revealButton || !state.copyButton ||
        !state.probeModelsButton)
        return false;

    SendMessageW(state.name, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"渚嬪 鍏徃 DeepSeek"));
    SendMessageW(state.apiUrl, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"https://api.example.com/v1"));
    SendMessageW(state.apiKey, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"绮樿创 API Key"));
    SendMessageW(state.model, CB_SETCUEBANNER, 0, reinterpret_cast<LPARAM>(L"鎺㈡祴鍚庨€夋嫨锛屾垨鎵嬪姩杈撳叆妯″瀷"));
    SendMessageW(state.imageBaseUrl, EM_SETCUEBANNER, TRUE,
                 reinterpret_cast<LPARAM>(L"鍙€夛紝渚嬪 http://127.0.0.1:8188/v1"));
    SendMessageW(state.imageModel, EM_SETCUEBANNER, TRUE,
                 reinterpret_cast<LPARAM>(L"鍙€夛紝渚嬪 Z-Image-Turbo"));
    SendMessageW(state.imageApiKey, EM_SETCUEBANNER, TRUE,
                 reinterpret_cast<LPARAM>(L"鍙€夛紱鏈湴绔偣鐣欑┖"));
    state.RebuildFonts();
    state.LoadProfiles();
    return true;
}

} // namespace

bool ShowDesktopAiSettingsPage(HWND desktopSettingsWindow) {
    if (!desktopSettingsWindow || !IsWindow(desktopSettingsWindow)) return false;
    PageState* state = StateFor(desktopSettingsWindow);
    if (!state) {
        auto owned = std::make_unique<PageState>();
        owned->parent = desktopSettingsWindow;
        if (!CreatePage(*owned)) return false;
        state = owned.release();
        SetPropW(desktopSettingsWindow, kStateProperty, reinterpret_cast<HANDLE>(state));
        SetWindowSubclass(desktopSettingsWindow, ParentSubclass, kParentSubclassId, 0);
    }
    state->LoadProfiles();
    state->Layout();
    ShowWindow(state->panel, SW_SHOW);
    SetWindowPos(state->panel, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    InvalidateRect(state->panel, nullptr, FALSE);
    return true;
}

void HideDesktopAiSettingsPage(HWND desktopSettingsWindow) {
    if (auto* state = StateFor(desktopSettingsWindow); state && state->panel)
        ShowWindow(state->panel, SW_HIDE);
}

bool DesktopAiSettingsPageVisible(HWND desktopSettingsWindow) {
    const auto* state = StateFor(desktopSettingsWindow);
    return state && state->panel && IsWindowVisible(state->panel);
}

} // namespace whaledesk::wallpaper
