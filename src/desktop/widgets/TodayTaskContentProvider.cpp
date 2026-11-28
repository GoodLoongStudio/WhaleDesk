#include "whaledesk/TodayTaskContentProvider.h"

#include "whaledesk/TodayTaskStore.h"
#include "whaledesk/TodayTaskPresentation.h"

#include <chrono>
#include <cstdint>
#include <string>
#include <utility>

namespace whaledesk::desktop {
namespace {

bool Fail(std::wstring* error, std::wstring message) {
    if (error) *error = std::move(message);
    return false;
}

std::uint64_t NowUnixMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::system_clock::now().time_since_epoch())
                                          .count());
}

} // namespace

bool TodayTaskContentProvider::CaptureProviderSnapshot(ProviderSnapshot* snapshot, std::wstring* error) {
    if (!snapshot) return Fail(error, L"Today Tasks provider snapshot 输出不能为空。");
    *snapshot = {};

    TodayTaskSnapshot loaded;
    std::wstring loadError;
    const bool ok = TodayTaskStore::Load(&loaded, &loadError) && loaded.valid;

    TodayTaskProviderInput input;
    input.loaded = ok;
    input.observedAtUnixMs = NowUnixMs();
    input.generation = ok ? loaded.generation : 0;
    // 待办是本地持久数据:读不出来是"内容坏了",不是离线。这个字段严格按事实填,
    // 不为了让六态好看一点而拿 Failed 冒充 Offline。
    input.failure = ok ? ProviderFailureKind::None : ProviderFailureKind::Corrupt;
    input.errorText = loadError;
    if (ok) input.items = loaded.items;

    *snapshot = BuildTodayTaskProviderSnapshot(input);
    if (error) *error = ok ? std::wstring{} : loadError;
    return true;
}

bool TodayTaskContentProvider::Capture(content::ContentDataValues* values, std::wstring* error) {
    if (!values) return Fail(error, L"Today Tasks Content data 输出不能为空。");
    values->clear();

    ProviderSnapshot snapshot;
    std::wstring loadError;
    if (!CaptureProviderSnapshot(&snapshot, &loadError)) {
        if (error) *error = loadError;
        return false;
    }

    // 只有快照的值被发布出去。组件读到的 tasks.available / tasks.state / 计数 / 行
    // 都来自同一份快照,不存在"计数是新的、行是旧的"。
    *values = snapshot.values;

    if (error) *error = loadError;
    return true;
}

bool TodayTaskContentProvider::SelfTest() {
    content::ContentDataValues values;
    std::wstring error;
    if (!Capture(&values, &error)) return false;
    const auto pending = values.find(L"tasks.pending");
    const auto marker = values.find(L"tasks.item0.marker");
    const auto state = values.find(L"tasks.state");
    return pending != values.end() && std::holds_alternative<std::int64_t>(pending->second) &&
           marker != values.end() && std::holds_alternative<std::wstring>(marker->second) &&
           state != values.end() && std::holds_alternative<std::wstring>(state->second);
}

} // namespace whaledesk::desktop
