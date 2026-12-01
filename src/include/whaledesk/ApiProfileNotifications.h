#pragma once

#include "whaledesk/WhaleSearchBandPolicy.h"  // T05:helper 类名(纯数据,无 Windows 头)

#include <windows.h>

namespace whaledesk::api_profile_notifications {

inline constexpr wchar_t kChangedMessageName[] = L"WhaleDesK.ApiProfilesChanged.v1";
inline constexpr wchar_t kHarnessStopEvent[] = L"Local\\WhaleDesK.Native.Harness.Background.Stop";

inline UINT ChangedMessage() {
    static const UINT message = RegisterWindowMessageW(kChangedMessageName);
    return message;
}

inline void NotifyRuntimeConsumers() {
    const UINT message = ChangedMessage();
    if (message != 0) {
        // T05:搜索框挂带后是子窗口,FindWindowW 枚举不到;helper 顶层窗是
        // 唯一跨进程接触点,HelperProc 再把该注册消息转给搜索窗自身处理。
        if (const HWND helper = FindWindowW(search_band::kSearchBandHelperClass, nullptr))
            PostMessageW(helper, message, 0, 0);
    }

    // The background Harness owner materializes provider settings at startup.
    // Stop it after a profile change so the next launch consumes the new default.
    if (HANDLE event = OpenEventW(EVENT_MODIFY_STATE, FALSE, kHarnessStopEvent)) {
        SetEvent(event);
        CloseHandle(event);
    }
}

} // namespace whaledesk::api_profile_notifications
