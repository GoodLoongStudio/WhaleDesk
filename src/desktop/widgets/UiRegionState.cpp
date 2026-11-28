#include "whaledesk/UiRegionState.h"

#include "whaledesk/WidgetDataActionContract.h"

namespace whaledesk::desktop {

UiRegionPresentation DescribeUiRegion(UiRegionState state, std::wstring_view detail) {
    UiRegionPresentation presentation;
    presentation.state = state;
    presentation.detail = std::wstring(detail);

    switch (state) {
    case UiRegionState::Loading:
        presentation.title = L"正在加载…";
        break;
    case UiRegionState::Empty:
        presentation.title = L"没有内容";
        presentation.interactive = true;
        break;
    case UiRegionState::Error:
        presentation.title = L"出错了";
        presentation.offersRetry = true;
        presentation.retryLabel = L"重试";
        break;
    case UiRegionState::Offline:
        presentation.title = L"无法连接网络";
        presentation.offersRetry = true;
        presentation.retryLabel = L"重新连接";
        break;
    case UiRegionState::Revoked:
        presentation.title = L"权限已被撤销";
        break;
    }
    return presentation;
}

std::optional<UiRegionState> UiRegionStateFromProvider(ProviderState state) noexcept {
    switch (state) {
    case ProviderState::Loading: return UiRegionState::Loading;
    case ProviderState::Empty: return UiRegionState::Empty;
    case ProviderState::Offline: return UiRegionState::Offline;
    case ProviderState::Failed: return UiRegionState::Error;
    case ProviderState::Revoked: return UiRegionState::Revoked;
    case ProviderState::Available: break;
    }
    return std::nullopt;
}

bool DescribeProviderRegion(const ProviderSnapshot& snapshot, std::uint64_t nowUnixMs,
                            UiRegionPresentation* out) {
    if (!out) return false;
    const ProviderSnapshotVerdict verdict = JudgeProviderSnapshot(snapshot, nowUnixMs);
    if (verdict.usable) return false;

    // 过期内容与"从来没有内容"要分开说:组件显示旧数据时,用户看到的应该是"这份数据过期了",
    // 而不是"今天什么都没有"。Judge 已经把 stale 标出来,这里只是别把它压回 Empty。
    const auto mapped = UiRegionStateFromProvider(snapshot.state);
    const UiRegionState state = verdict.stale ? UiRegionState::Error
                                              : mapped.value_or(UiRegionState::Error);
    std::wstring detail = verdict.reason;
    if (detail.empty()) detail = snapshot.statusText;
    *out = DescribeUiRegion(state, detail);
    return true;
}

} // namespace whaledesk::desktop
