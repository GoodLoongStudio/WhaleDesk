// CAP-05:组件数据与动作的公共契约。
//
// 现状是三个 Provider 三种结构、零个动作注册表。这份测试钉的是契约的**判定规则**,
// 尤其是三条最容易被"看起来能用"糊过去的:
//   · 没有时间戳的快照不能算新鲜 —— 假装新鲜比说不可信更坏,组件会把不知道多久以前的
//     数据当"现在"显示;
//   · 空与离线不是一回事 —— 把离线显示成空,用户会以为自己的日程真的空了;
//   · 同一个 operationId 重复请求必须得到同一个结果并标记为回放 ——
//     重复点击不得产生第二次副作用,也不得让用户以为失败了。
//
// 全部在本机实跑:契约是纯逻辑,不需要 Windows。
#include "whaledesk/WidgetDataActionContract.h"
#include "whaledesk/WhaleWidgetLayoutPolicy.h"
#include "whaledesk/TodayTaskPresentation.h"
#include "whaledesk/UiRegionState.h"
#include "whaledesk/WeatherProviderSnapshot.h"
#include "whaledesk/TimeProviderSnapshot.h"
#include "whaledesk/WidgetSettings.h"
#include "whaledesk/WidgetVisualStateRules.h"
#include "whaledesk/SystemTelemetryFormat.h"
#include "whaledesk/WhaleMemoryStore.h"

#include <cstdio>
#include <string>

namespace whaledesk::desktop {
namespace {

int g_failures = 0;
int g_checks = 0;

void Check(bool ok, const std::string& what) {
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::printf("FAIL  %s\n", what.c_str());
    }
}

ProviderSnapshot Fresh() {
    ProviderSnapshot snapshot;
    snapshot.providerId = L"tasks";
    snapshot.generation = 7;
    snapshot.observedAtUnixMs = 100000;
    snapshot.validForMs = 60000;
    snapshot.state = ProviderState::Available;
    snapshot.values.emplace(L"tasks.total", content::PropertyValue{std::int64_t(3)});
    return snapshot;
}

WidgetActionDefinition CompleteTask() {
    WidgetActionDefinition definition;
    definition.id = L"tasks.complete";
    definition.targetProviderId = L"tasks";
    definition.summary = L"完成一条待办";
    definition.requiresWritePermission = true;
    definition.idempotent = true;
    return definition;
}

WidgetActionRequest Complete(std::wstring operationId) {
    WidgetActionRequest request;
    request.actionId = L"tasks.complete";
    request.targetId = L"t1";
    request.operationId = std::move(operationId);
    return request;
}

TodayTaskItem Task(std::wstring id, bool completed) {
    TodayTaskItem item;
    item.id = std::move(id);
    item.title = L"标题";
    item.detail = L"今天";
    item.completed = completed;
    return item;
}

whaledesk::wallpaper::NativeWeatherSnapshot WeatherSnapshot(std::int64_t observedAtUnixMs) {
    whaledesk::wallpaper::NativeWeatherSnapshot weather;
    weather.valid = true;
    weather.location = L"杭州";
    weather.temperatureC = 23;
    weather.highC = 26;
    weather.lowC = 18;
    weather.weatherCode = 1;
    weather.condition = L"晴";
    weather.observedAtUnixMs = observedAtUnixMs;
    return weather;
}

whaledesk::desktop::ClockSnapshot Clock(std::int64_t observedAtUnixMs,
                                       std::uint16_t hour = 14,
                                       std::uint16_t minute = 30,
                                       std::uint16_t second = 15) {
    whaledesk::desktop::ClockSnapshot clock;
    clock.observedAtUnixMs = observedAtUnixMs;
    clock.year = 2026;
    clock.month = 11;
    clock.day = 29;
    clock.dayOfWeek = 0;  // Sunday (DayOfWeekName: 0 = Sunday)
    clock.hour = hour;
    clock.minute = minute;
    clock.second = second;
    return clock;
}

TodayTaskProviderInput ProviderInput() {
    TodayTaskProviderInput input;
    input.loaded = true;
    input.observedAtUnixMs = 200000;
    input.generation = 3;
    input.items = {Task(L"t0", true), Task(L"t1", false), Task(L"t2", false)};
    return input;
}

} // namespace
} // namespace whaledesk::desktop

int wmain() {
    using namespace whaledesk::desktop;

    // ---- 1. 快照判定 ----
    const auto fresh = Fresh();
    Check(JudgeProviderSnapshot(fresh, 100000).usable, "有效期内的快照可用。");
    Check(JudgeProviderSnapshot(fresh, 160000).usable, "刚好在有效期边界上仍可用。");
    const auto stale = JudgeProviderSnapshot(fresh, 100000 + 60000 + 1);
    Check(!stale.usable, "过期内容不可用。");
    Check(stale.stale, "过期要被单独标记 —— 『显示旧数据』和『没有数据』是两个信息。");

    // 没有时间戳就不能判断新鲜。返回 false,而不是假设它新鲜。
    auto timeless = Fresh();
    timeless.observedAtUnixMs = 0;
    const auto timelessVerdict = JudgeProviderSnapshot(timeless, 100000);
    Check(!timelessVerdict.usable, "没有观察时间的快照不算可用。");
    Check(timelessVerdict.stale, "没有时间戳按过期处理,而不是按新鲜处理。");

    // 四种不可用状态各自可辨,不许合成一个"无数据"。
    for (const auto state : {ProviderState::Loading, ProviderState::Offline,
                             ProviderState::Failed, ProviderState::Revoked}) {
        auto snapshot = Fresh();
        snapshot.state = state;
        const auto verdict = JudgeProviderSnapshot(snapshot, 100000);
        Check(!verdict.usable, std::string("状态 ") + ToString(state) + " 不可用。");
        Check(!verdict.reason.empty(), std::string("状态 ") + ToString(state) + " 必须带一句说明。");
    }
    auto empty = Fresh();
    empty.state = ProviderState::Empty;
    empty.values.clear();
    Check(JudgeProviderSnapshot(empty, 100000).usable,
          "空是可用状态 —— 它要显示『还没有内容』,而不是报错。");
    Check(!ProviderStateShowsContent(ProviderState::Revoked), "撤销后不得再显示内容。");
    Check(ProviderStateShowsContent(ProviderState::Empty), "空仍算有内容要显示。");

    // ---- 2. 动作注册表 ----
    WidgetActionRegistry registry;
    registry.Register(CompleteTask());
    Check(registry.Find(L"tasks.complete") != nullptr, "注册过的动作查得到。");
    Check(registry.Find(L"tasks.notThere") == nullptr, "没注册的动作查不到。");
    Check(registry.Definitions().size() == 1, "定义表里就一条。");

    auto calls = 0;
    const auto handler = [&calls](const WidgetActionRequest&) {
        ++calls;
        return true;
    };

    // 未知动作:明确拒绝。
    WidgetActionRequest unknown;
    unknown.actionId = L"tasks.deleteEverything";
    unknown.operationId = L"op-unknown";
    const auto unknownResult = registry.Dispatch(unknown, handler);
    Check(!unknownResult.accepted, "未知动作不被受理。");
    Check(unknownResult.code == L"UnknownAction", "未知动作的代码是 UnknownAction。");
    Check(calls == 0, "未知动作不会执行到 handler。");

    // 缺幂等凭据:拒绝。放行意味着重复点击会执行两次。
    WidgetActionRequest noOperation;
    noOperation.actionId = L"tasks.complete";
    const auto noOperationResult = registry.Dispatch(noOperation, handler);
    Check(!noOperationResult.accepted, "没有 operationId 的请求被拒绝。");
    Check(calls == 0, "没有凭据不会执行。");

    // 权限撤销:拒绝,而不是继续执行。
    const auto revoked = registry.Dispatch(Complete(L"op-revoked"), handler, /*permissionRevoked=*/true);
    Check(!revoked.accepted, "权限撤销后动作被拒绝。");
    Check(revoked.code == L"Revoked", "撤销有它自己的代码。");
    Check(calls == 0, "撤销后没有执行。");

    // 正常执行一次。
    const auto first = registry.Dispatch(Complete(L"op-1"), handler);
    Check(first.accepted && first.succeeded, "第一次执行成功。");
    Check(!first.replayed, "第一次不是回放。");
    Check(calls == 1, "handler 只被调用一次。");

    // 同一个凭据再来:回放同一个结果,不再执行。
    const auto replay = registry.Dispatch(Complete(L"op-1"), handler);
    Check(replay.accepted && replay.succeeded, "重复请求得到同样的成功结果。");
    Check(replay.replayed, "重复请求标记为回放 —— 调用方要知道这不是新执行。");
    Check(calls == 1, "重复点击没有产生第二次副作用。");

    // 没有实现的动作:说清没有实现,而不是失败得像一次错误。
    WidgetActionDefinition pending;
    pending.id = L"media.playPause";
    pending.summary = L"播放/暂停";
    registry.Register(pending);
    const auto notImplemented = registry.Dispatch(Complete(L"op-media"), nullptr);
    Check(!notImplemented.succeeded, "没有 handler 的动作不成功。");
    Check(notImplemented.code == L"NotImplemented",
          "代码是 NotImplemented —— 与『执行了但失败』分开,重试不会有变化。");

    // handler 返回失败:结果记不下来(下一次还应重试),且代码可辨。
    auto failing = 0;
    const auto failHandler = [&failing](const WidgetActionRequest&) {
        ++failing;
        return false;
    };
    const auto failed = registry.Dispatch(Complete(L"op-fail"), failHandler);
    Check(!failed.succeeded && failed.code == L"Failed", "失败的动作用于 Failed。");
    Check(!registry.HasExecuted(L"op-fail"),
          "失败不记入已执行 —— 否则同一个凭据再也重试不了,而它本该可以。");

    // 恢复:重启后同一个迟到请求仍应得到同一答案。
    WidgetActionRegistry restored;
    restored.Register(CompleteTask());
    restored.Remember(L"op-1", first);
    Check(restored.HasExecuted(L"op-1"), "跨会话记住凭据。");
    const auto late = restored.Dispatch(Complete(L"op-1"), handler);
    Check(late.succeeded && late.replayed, "重启后迟到的重复请求仍得到同一结果。");
    Check(calls == 1, "并且没有重新执行。");

    // ---- 3. 生产接线:待办 Provider 六态 ----
    //
    // 这一节钉的是"契约真的被官方 Provider 用上了",而不是一个只有测试在用的形状。
    const auto input = ProviderInput();
    const auto available = BuildTodayTaskProviderSnapshot(input);
    Check(available.state == ProviderState::Available, "有数据时状态是 Available。");
    Check(available.statusText == L"3 项待办", "状态文案报真实数量。");
    Check(JudgeProviderSnapshot(available, input.observedAtUnixMs).usable, "刚取到的快照可用。");
    Check(available.values.count(L"tasks.total") == 1, "计数进了内容可绑定的 values。");
    Check(std::holds_alternative<std::int64_t>(available.values.at(L"tasks.completed")) &&
              std::get<std::int64_t>(available.values.at(L"tasks.completed")) == 1,
          "已完成数来自快照,不是另算一个。");
    Check(available.values.count(L"tasks.state") == 1, "六态本身也是可绑定数据。");

    const auto card = BuildTodayTaskCardModel(available, 4, input.observedAtUnixMs);
    Check(card.valid && card.rows.size() == 3, "卡片行由同一份快照构造。");
    Check(card.rows[0].id == L"t0", "行带着待办 id —— 点击才能说清要完成哪一条。");
    Check(card.rows[0].completed && !card.rows[1].completed, "完成标记来自快照。");

    // 空:问过了,确实没有。它是可用状态,而且要显示成空态。
    auto emptyInput = ProviderInput();
    emptyInput.items.clear();
    const auto emptySnapshot = BuildTodayTaskProviderSnapshot(emptyInput);
    Check(emptySnapshot.state == ProviderState::Empty, "没有待办时状态是 Empty,不是 Failed。");
    Check(JudgeProviderSnapshot(emptySnapshot, emptyInput.observedAtUnixMs).usable,
          "空是可用状态 —— 它要显示『还没有待办』,而不是报错。");
    const auto emptyCard = BuildTodayTaskCardModel(emptySnapshot, 4, emptyInput.observedAtUnixMs);
    Check(emptyCard.valid && emptyCard.rows.empty(), "空态卡片有效但没有行。");
    Check(emptyCard.progress == 0.0f, "空态进度是 0,不是满格。");

    // 离线与失败:都不是"没有数据",而且彼此可辨。
    auto offlineInput = ProviderInput();
    offlineInput.loaded = false;
    offlineInput.failure = ProviderFailureKind::Unreachable;
    offlineInput.errorText = L"连不上待办服务";
    const auto offline = BuildTodayTaskProviderSnapshot(offlineInput);

    auto failedInput = ProviderInput();
    failedInput.loaded = false;
    failedInput.failure = ProviderFailureKind::Corrupt;
    failedInput.errorText = L"待办文件损坏";
    const auto failedSnapshot = BuildTodayTaskProviderSnapshot(failedInput);

    Check(offline.state == ProviderState::Offline, "不可达是 Offline。");
    Check(failedSnapshot.state == ProviderState::Failed, "数据损坏是 Failed。");
    Check(emptySnapshot.state != offline.state && emptySnapshot.state != failedSnapshot.state &&
              offline.state != failedSnapshot.state,
          "空/离线/失败三态不合并 —— 合成一个『无数据』会同时骗到三类用户。");
    Check(offline.statusText == L"连不上待办服务" && failedSnapshot.statusText == L"待办文件损坏",
          "失败原因原样带给用户,不换成通用文案。");
    Check(offline.statusText != failedSnapshot.statusText, "离线与失败的说明不相同。");
    Check(!JudgeProviderSnapshot(offline, offlineInput.observedAtUnixMs).usable &&
              !JudgeProviderSnapshot(failedSnapshot, failedInput.observedAtUnixMs).usable,
          "离线与失败都不可用。");
    Check(!BuildTodayTaskCardModel(offline, 4, offlineInput.observedAtUnixMs).valid &&
              !BuildTodayTaskCardModel(offline, 4, offlineInput.observedAtUnixMs).statusText.empty(),
          "离线卡片无效,但卡片上有话说。");

    // 没有时间戳:契约按不可用处理。Provider 必须真的给出时间戳,否则卡片永远不可用。
    auto timelessInput = ProviderInput();
    timelessInput.observedAtUnixMs = 0;
    const auto timelessSnapshot = BuildTodayTaskProviderSnapshot(timelessInput);
    Check(!JudgeProviderSnapshot(timelessSnapshot, 200000).usable, "无时间戳的快照不可用。");
    Check(!BuildTodayTaskCardModel(timelessSnapshot, 4, 200000).valid, "无时间戳构造出的卡片无效。");

    // 过期:有过期内容,但不能再当"现在"显示。
    const auto staleCard = BuildTodayTaskCardModel(
        available, 4, input.observedAtUnixMs + kTodayTaskValidForMs + 1);
    Check(!staleCard.valid && !staleCard.statusText.empty(), "过期快照的卡片无效且有说明。");

    // ---- 3b. 天气 Provider:有效期 20 分钟、无时间戳不可用、离线与失败不合并 ----
    const std::int64_t weatherNow = 1700000000000;
    const auto weather = BuildWeatherProviderSnapshot(WeatherSnapshot(weatherNow), weatherNow);
    Check(weather.state == ProviderState::Available, "有数据的天气快照是 Available。");
    Check(weather.validForMs == 20ull * 60ull * 1000ull, "天气有效期是 20 分钟。");
    Check(JudgeProviderSnapshot(weather, static_cast<std::uint64_t>(weatherNow)).usable,
          "刚取到的天气可用。");
    Check(JudgeProviderSnapshot(weather, static_cast<std::uint64_t>(weatherNow + 1199 * 1000)).usable,
          "1199 秒时仍在有效期内。");
    Check(!JudgeProviderSnapshot(weather, static_cast<std::uint64_t>(weatherNow + 1201 * 1000)).usable,
          "1201 秒时已过期 —— 20 分钟是边界,不是近似值。");
    Check(weather.values.count(L"weather.temperatureC") == 1 &&
              std::holds_alternative<std::int64_t>(weather.values.at(L"weather.temperatureC")),
          "温度进了可绑定的 values。");

    // 没有观察时间:即使 valid 也不能算新鲜。旧缓存不能以"现在"的身份被画出来。
    const auto timelessWeather = BuildWeatherProviderSnapshot(WeatherSnapshot(0), weatherNow);
    Check(!JudgeProviderSnapshot(timelessWeather, static_cast<std::uint64_t>(weatherNow)).usable,
          "无观察时间的天气不可用。");
    Check(timelessWeather.statusText.find(L"观察时间") != std::wstring::npos,
          "并且说明缺的是观察时间,不是笼统的『暂不可用』。");

    // 时间戳在将来(时钟回拨/缓存被改):不能用来证明数据是新的。
    const auto futureWeather =
        BuildWeatherProviderSnapshot(WeatherSnapshot(weatherNow + 3600 * 1000), weatherNow);
    Check(futureWeather.observedAtUnixMs == 0, "未来时间戳按『不知道』处理。");
    Check(!JudgeProviderSnapshot(futureWeather, static_cast<std::uint64_t>(weatherNow)).usable,
          "未来时间戳的天气不可用。");

    auto unreachable = WeatherSnapshot(0);
    unreachable.valid = false;
    unreachable.failure = whaledesk::wallpaper::WeatherFetchFailure::Unreachable;
    unreachable.status = L"天气网络暂不可用";
    const auto offlineWeather = BuildWeatherProviderSnapshot(unreachable, weatherNow);

    auto corrupt = WeatherSnapshot(0);
    corrupt.valid = false;
    corrupt.failure = whaledesk::wallpaper::WeatherFetchFailure::Corrupt;
    corrupt.status = L"Open-Meteo 响应缺字段";
    const auto failedWeather = BuildWeatherProviderSnapshot(corrupt, weatherNow);

    auto notFetched = WeatherSnapshot(0);
    notFetched.valid = false;
    const auto loadingWeather = BuildWeatherProviderSnapshot(notFetched, weatherNow);

    Check(offlineWeather.state == ProviderState::Offline, "网络不可达是 Offline。");
    Check(failedWeather.state == ProviderState::Failed, "数据坏是 Failed。");
    Check(loadingWeather.state == ProviderState::Loading, "还没取到第一份数据是 Loading。");
    Check(offlineWeather.state != failedWeather.state &&
              failedWeather.state != loadingWeather.state &&
              offlineWeather.state != loadingWeather.state,
          "离线/失败/加载三态不合并 —— 用户的下一步完全不同。");
    Check(offlineWeather.statusText == L"天气网络暂不可用" &&
              failedWeather.statusText == L"Open-Meteo 响应缺字段",
          "失败原因原样带给用户。");
    Check(!offlineWeather.values.count(L"weather.available") ||
              !std::get<bool>(offlineWeather.values.at(L"weather.available")),
          "不可用时内容侧读到的是 available=false。");

    // ---- 3c. 时钟 Provider:永远 Available,但必须带时间戳,有效期 1 秒 ----
    const std::int64_t clockNow = 1700000000000;
    const auto clock = BuildTimeProviderSnapshot(Clock(clockNow));
    Check(clock.state == ProviderState::Available, "时钟永远是 Available —— 没有网络/缓存/取不到这回事。");
    Check(clock.validForMs == 1000ull, "时钟有效期 1 秒:超过 1 秒没更新就该报过期。");
    Check(clock.providerId == L"time", "providerId 是 time。");
    Check(JudgeProviderSnapshot(clock, static_cast<std::uint64_t>(clockNow)).usable,
          "刚读到的时钟可用。");
    Check(JudgeProviderSnapshot(clock, static_cast<std::uint64_t>(clockNow + 999)).usable,
          "999 毫秒时仍在有效期内。");
    Check(!JudgeProviderSnapshot(clock, static_cast<std::uint64_t>(clockNow + 1001)).usable,
          "1001 毫秒时已过期 —— 1 秒是边界,不是近似值。");
    Check(clock.statusText == L"14:30:15", "statusText 是 HH:MM:SS 格式。");
    Check(std::holds_alternative<std::int64_t>(clock.values.at(L"time.hour")) &&
              std::get<std::int64_t>(clock.values.at(L"time.hour")) == 14,
          "hour 进了可绑定的 values。");
    Check(std::holds_alternative<std::int64_t>(clock.values.at(L"time.minute")) &&
              std::get<std::int64_t>(clock.values.at(L"time.minute")) == 30,
          "minute 进了可绑定的 values。");
    Check(clock.values.count(L"time.date") &&
              std::get<std::wstring>(clock.values.at(L"time.date")) == L"2026-11-29",
          "date 进了可绑定的 values。");
    Check(clock.values.count(L"time.dayOfWeek") &&
              std::get<std::wstring>(clock.values.at(L"time.dayOfWeek")) == L"周日",
          "dayOfWeek 进了可绑定的 values(中文简称)。");

    // 没有观察时间:时钟也不会变成 Offline/Failed —— 它仍然是 Available,
    // 但 statusText 会点明"缺少观察时间",Judge 会判不可用。
    const auto timelessClock = BuildTimeProviderSnapshot(Clock(0));
    Check(timelessClock.state == ProviderState::Available,
          "时钟没有时间戳时仍然是 Available(时钟不存在'取不到'这回事)。");
    Check(timelessClock.statusText.find(L"观察时间") != std::wstring::npos,
          "并且 statusText 点明缺的是观察时间。");
    Check(!JudgeProviderSnapshot(timelessClock, static_cast<std::uint64_t>(clockNow)).usable,
          "无观察时间的时钟不可用。");

    // ---- 4. 动作走注册表唯一入口 ----
    WidgetActionRegistry taskRegistry;
    taskRegistry.Register(CompleteTask());
    auto writes = 0;
    std::wstring lastWritten;
    const auto write = [&writes, &lastWritten](std::wstring_view id) {
        ++writes;
        lastWritten = std::wstring(id);
        return true;
    };

    const auto click = CompleteTodayTaskThroughRegistry(taskRegistry, L"t1", L"op-click-1", write);
    Check(click.accepted && click.succeeded && !click.replayed, "第一次点击完成待办成功。");
    Check(writes == 1 && lastWritten == L"t1", "写入落在被点击的那一条上。");

    // 同一个 operationId 再派发:回放,不二次执行。
    const auto replayClick = CompleteTodayTaskThroughRegistry(taskRegistry, L"t1", L"op-click-1", write);
    Check(replayClick.succeeded && replayClick.replayed,
          "同一个 operationId 的重复派发是回放。");
    Check(writes == 1, "重复派发没有产生第二次写入 —— 这正是重复点击不得写两次的那条。");

    // 权限撤销:明确拒绝,并且没有写。
    const auto revokedClick =
        CompleteTodayTaskThroughRegistry(taskRegistry, L"t2", L"op-click-2", write, /*permissionRevoked=*/true);
    Check(!revokedClick.accepted && revokedClick.code == L"Revoked", "权限撤销时明确拒绝。");
    Check(writes == 1, "被撤销的请求没有写数据。");

    // 未注册的动作(宿主没接):拒绝而不是"什么也没发生"。
    WidgetActionRegistry bare;
    const auto unknownClick = CompleteTodayTaskThroughRegistry(bare, L"t1", L"op-click-3", write);
    Check(!unknownClick.accepted && unknownClick.code == L"UnknownAction",
          "没有注册动作时不执行,并说清不认识这个动作。");

    // ---- 5. 命中与绘制同一套几何 ----
    // 430x520 是设计画布,scale = 1:第 0/1/2 行分别在 y=160..204 / 209..253 / 258..302。
    Check(TodayTaskRowAtPoint(430.0f, 520.0f, 100.0f, 165.0f, 3) == 0, "第 0 行命中自己。");
    Check(TodayTaskRowAtPoint(430.0f, 520.0f, 100.0f, 214.0f, 3) == 1, "第 1 行命中自己。");
    Check(TodayTaskRowAtPoint(430.0f, 520.0f, 100.0f, 263.0f, 3) == 2, "第 2 行命中自己。");
    Check(TodayTaskRowAtPoint(430.0f, 520.0f, 5.0f, 165.0f, 3) == -1, "左侧留白不算命中。");
    Check(TodayTaskRowAtPoint(430.0f, 520.0f, 100.0f, 400.0f, 3) == -1, "没有第 4 行就不命中。");
    // 卡片被压得很矮时,放不下的行画不出来,也不该可点 —— 判据与 painter 的 break 相同。
    Check(TodayTaskRowAtPoint(430.0f, 200.0f, 100.0f, 170.0f, 4) == -1,
          "放不下的行不可点,否则用户点的是空白。");

    // ---- 6. UX-05:空/加载/错误/离线/撤销的统一判定 ----
    //
    // 这一节钉的是"界面没有内容可显示时该说什么、能不能操作、要不要给重试"。
    // 最容易糊过去的是"空"与"错误"被写成同一句 —— 空态给了重试按钮(按了还是空),
    // 错误态反而没有(用户只能干等)。
    const UiRegionState regionStates[] = {UiRegionState::Loading, UiRegionState::Empty,
                                          UiRegionState::Error, UiRegionState::Offline,
                                          UiRegionState::Revoked};
    int distinctTitles = 0;
    for (std::size_t i = 0; i < 5; ++i) {
        const auto first = DescribeUiRegion(regionStates[i]);
        Check(first.state == regionStates[i], "区域判定保留原状态。");
        Check(!first.title.empty(), "每种状态都有主文案。");
        bool unique = true;
        for (std::size_t j = 0; j < 5; ++j) {
            if (j == i) continue;
            if (DescribeUiRegion(regionStates[j]).title == first.title) unique = false;
        }
        if (unique) ++distinctTitles;
    }
    Check(distinctTitles == 5, "五态两两文案都不相同 —— 合成一句等于把五种情况合成一种。");

    Check(!DescribeUiRegion(UiRegionState::Empty).offersRetry,
          "空态不给重试入口 —— 请求成功过,再按一次还是空。");
    Check(DescribeUiRegion(UiRegionState::Empty).retryLabel.empty(), "空态没有重试文案。");
    Check(DescribeUiRegion(UiRegionState::Error).offersRetry, "错误态给重试。");
    Check(DescribeUiRegion(UiRegionState::Offline).offersRetry, "离线态给重试。");
    Check(!DescribeUiRegion(UiRegionState::Loading).offersRetry, "加载中不给重试。");
    Check(!DescribeUiRegion(UiRegionState::Revoked).offersRetry,
          "撤销不给重试 —— 重试不会恢复权限。");
    Check(DescribeUiRegion(UiRegionState::Error).retryLabel !=
              DescribeUiRegion(UiRegionState::Offline).retryLabel,
          "错误与离线的重试动作名不同(重试 / 重新连接)。");
    Check(DescribeUiRegion(UiRegionState::Empty).interactive &&
              !DescribeUiRegion(UiRegionState::Error).interactive,
          "只有空态保持可操作:错误态点它没有意义。");
    Check(DescribeUiRegion(UiRegionState::Error, L"待办文件损坏").detail == L"待办文件损坏",
          "错误原因原样透出,不被换成通用文案。");

    // 契约快照 → 区域判定:可用时不接管(返回 false),不可用时按状态映射。
    UiRegionPresentation region;
    Check(!DescribeProviderRegion(available, static_cast<std::uint64_t>(input.observedAtUnixMs), &region),
          "快照可用时不覆盖真实内容。");
    Check(DescribeProviderRegion(offline, static_cast<std::uint64_t>(offlineInput.observedAtUnixMs), &region) &&
              region.state == UiRegionState::Offline,
          "离线快照映射到离线区域。");
    Check(DescribeProviderRegion(failedSnapshot, static_cast<std::uint64_t>(failedInput.observedAtUnixMs), &region) &&
              region.state == UiRegionState::Error,
          "失败快照映射到错误区域。");
    Check(DescribeProviderRegion(
              available, static_cast<std::uint64_t>(input.observedAtUnixMs + kTodayTaskValidForMs + 1), &region) &&
              region.state == UiRegionState::Error && region.offersRetry,
          "过期内容按错误态处理,并给重试。");
    Check(!UiRegionStateFromProvider(ProviderState::Available).has_value(),
          "有内容不属于五态,映射返回空。");

    // ---- 7. WPRO-02:组件视觉状态规则 ----
    //
    // 这一节钉的是 ResolveWidgetVisual 的三条优先级(disabled > 无内容 > 状态)与
    // 全部 20 个输入组合(5 态 × {启用,停用} × {有内容,无内容})。规则函数是
    // 穷举可测的纯函数,那就穷举:漏测一个组合,就是漏掉一种"组件长错了"的样子。
    const UiRegionState allStates[] = {UiRegionState::Loading, UiRegionState::Empty,
                                       UiRegionState::Error, UiRegionState::Offline,
                                       UiRegionState::Revoked};
    int comboChecks = 0;
    for (const bool enabled : {true, false}) {
        for (const bool hasContent : {true, false}) {
            for (const auto state : allStates) {
                const auto spec = ResolveWidgetVisual(state, enabled, hasContent);
                std::string combo = std::string("组合 ") + (enabled ? "启用" : "停用") + "/" +
                                    (hasContent ? "有内容" : "无内容") + "/态" +
                                    std::to_string(static_cast<int>(state));
                if (!enabled) {
                    // 停用压过一切:无论五态与内容,输出一律是停用态。
                    Check(spec.dimFactor == kDimDisabled, combo + " 停用置灰最深。");
                    Check(!spec.interactive, combo + " 停用的组件不可交互。");
                    Check(!spec.showSpinner, combo + " 停用的组件不转圈。");
                    Check(!spec.offersRetry && spec.retryLabel.empty(),
                          combo + " 停用的组件不给重试入口。");
                    Check(spec.title == L"已停用" && spec.detail.empty(),
                          combo + " 停用文案就是一句『已停用』。");
                    Check(spec.textSource == WidgetTextSource::kDisabled,
                          combo + " 停用档文案来源是 Disabled。");
                } else if (!hasContent) {
                    // 启用但没有内容:文案/交互/重试沿用 DescribeUiRegion 的既有语义。
                    const auto expected = DescribeUiRegion(state);
                    Check(spec.textSource == WidgetTextSource::kRegionState,
                          combo + " 无内容档文案来源是 RegionState。");
                    Check(spec.title == expected.title && !spec.title.empty(),
                          combo + " 主文案与五态话术一致且非空。");
                    Check(spec.detail == expected.detail, combo + " 补充说明原样沿用。");
                    Check(spec.interactive == expected.interactive,
                          combo + " 可交互性与五态判定一致。");
                    Check(spec.offersRetry == expected.offersRetry,
                          combo + " 重试入口与五态判定一致。");
                    Check(spec.retryLabel == expected.retryLabel,
                          combo + " 重试文案与五态判定一致。");
                    Check(spec.showSpinner == (state == UiRegionState::Loading),
                          combo + " 只有加载中转圈 —— 把『等』说成『还在等』以外的状态是撒谎。");
                } else {
                    // 启用且有内容:正常态,不覆盖真实内容。
                    Check(spec.dimFactor == kDimNormal, combo + " 有内容时不置灰。");
                    Check(spec.interactive, combo + " 有内容的组件可交互。");
                    Check(!spec.showSpinner, combo + " 有内容时不转圈。");
                    Check(!spec.offersRetry && spec.retryLabel.empty(),
                          combo + " 有内容时不给重试。");
                    Check(spec.title.empty() && spec.detail.empty(),
                          combo + " 有内容时不覆盖组件的真实内容。");
                    Check(spec.textSource == WidgetTextSource::kContent,
                          combo + " 有内容档文案来源是 Content。");
                }
                ++comboChecks;
            }
        }
    }
    Check(comboChecks == 20, "5 态 × 2 启停 × 2 内容 = 20 组合全部穷举。");

    // 置灰系数逐态钉值(含正常与停用),防止有人"顺手调一下"而没人发现。
    Check(ResolveWidgetVisual(UiRegionState::Loading, true, false).dimFactor == 0.85f,
          "加载中置灰 0.85。");
    Check(ResolveWidgetVisual(UiRegionState::Empty, true, false).dimFactor == 0.7f,
          "空态置灰 0.7。");
    Check(ResolveWidgetVisual(UiRegionState::Error, true, false).dimFactor == 0.7f,
          "错误置灰 0.7。");
    Check(ResolveWidgetVisual(UiRegionState::Offline, true, false).dimFactor == 0.6f,
          "离线置灰 0.6。");
    Check(ResolveWidgetVisual(UiRegionState::Revoked, true, false).dimFactor == 0.5f,
          "撤销置灰 0.5。");
    Check(ResolveWidgetVisual(UiRegionState::Empty, true, true).dimFactor == 1.0f,
          "有内容不置灰(dim=1.0)。");
    Check(ResolveWidgetVisual(UiRegionState::Empty, false, true).dimFactor == 0.45f,
          "停用置灰 0.45,且压过内容与状态。");

    // 反空洞不变式:不是每个组合各说各话,规则之间还要互不矛盾。
    bool disabledNeverInteractive = true;
    bool enabledEmptyHasRetryLabel = true;
    for (const auto state : allStates) {
        if (ResolveWidgetVisual(state, false, false).interactive ||
            ResolveWidgetVisual(state, false, true).interactive) {
            disabledNeverInteractive = false;
        }
        if (ResolveWidgetVisual(state, true, false).offersRetry !=
            !ResolveWidgetVisual(state, true, false).retryLabel.empty()) {
            enabledEmptyHasRetryLabel = false;
        }
    }
    Check(disabledNeverInteractive, "不变式:停用的组件在任何状态下都不可交互。");
    Check(enabledEmptyHasRetryLabel, "不变式:给重试就必有文案,不给则文案为空。");

    // 置灰系数单调有序:越"说不清原因"越灰。顺序倒挂等于视觉语言自相矛盾。
    Check(kDimNormal > kDimLoading && kDimLoading > kDimEmpty && kDimEmpty == kDimError &&
              kDimError > kDimOffline && kDimOffline > kDimRevoked &&
              kDimRevoked > kDimDisabled,
          "不变式:置灰深度单调有序(正常>加载>空/错误>离线>撤销>停用)。");

    // 组件设置 schema:默认值本身必须能过自己的校验器,否则第一次打开设置
    // 就会给用户一个“保存失败”的红字。
    for (const auto preset : {NativeWidgetPreset::GlassClock, NativeWidgetPreset::TodayTasks,
                              NativeWidgetPreset::WeatherGlass, NativeWidgetPreset::CalendarMonth,
                              NativeWidgetPreset::BatteryStatus, NativeWidgetPreset::SystemMeter,
                              NativeWidgetPreset::DeskPet, NativeWidgetPreset::NowPlaying,
                              NativeWidgetPreset::StockQuote, NativeWidgetPreset::WebPanel,
                              NativeWidgetPreset::VideoPanel}) {
        for (const auto& definition : WidgetSettingsForPreset(preset)) {
            std::wstring error;
            NormalizeWidgetSettingValue(definition, definition.defaultValue, &error);
            Check(error.empty(), "组件设置默认值必须合法");
        }
    }
    const auto clockSettings = WidgetSettingsForPreset(NativeWidgetPreset::GlassClock);
    const auto* clockFormat = FindWidgetSetting(clockSettings, L"format");
    Check(clockFormat && clockFormat->defaultValue == L"24", "时钟默认 24 小时制。");

    // 常用模板:每一张卡片都拿得到同一组键,而且这些键真的会被宿主读。
    for (const auto preset : {NativeWidgetPreset::GlassClock, NativeWidgetPreset::TodayTasks,
                              NativeWidgetPreset::WeatherGlass, NativeWidgetPreset::CalendarMonth,
                              NativeWidgetPreset::BatteryStatus, NativeWidgetPreset::SystemMeter,
                              NativeWidgetPreset::DeskPet, NativeWidgetPreset::NowPlaying,
                              NativeWidgetPreset::StockQuote, NativeWidgetPreset::WebPanel,
                              NativeWidgetPreset::VideoPanel}) {
        const auto schema = WidgetSettingsForPreset(preset);
        for (const wchar_t* key : {L"cornerRadius", L"glassTint", L"showBorder", L"showGlow",
                                   L"clickThrough", L"locked", L"refreshSeconds"}) {
            Check(FindWidgetSetting(schema, key) != nullptr, "常用模板每张卡片都有该键");
        }
    }
    const auto commonSettings = CommonWidgetSettings();
    const auto* corner = FindWidgetSetting(commonSettings, L"cornerRadius");
    Check(corner && corner->defaultValue == L"32" && corner->hasRange && corner->maximum == 64,
          "圆角默认 32、上限 64:未设置时与旧版零差异。");
    const auto* opacity = FindWidgetSetting(commonSettings, L"glassTint");
    Check(opacity && opacity->defaultValue == L"100", "玻璃浓淡默认 100%。");
    std::wstring toleranceError;
    Check(corner && NormalizeWidgetSettingValue(*corner, L"999", &toleranceError).empty() &&
              !toleranceError.empty(), "超范围的圆角被拒绕。");

    // 自定义参数:键名限定在 INI 能写能读的字符里;模板键被识别为“会生效”。
    Check(IsValidCustomParameterKey(L"myKey") && IsValidCustomParameterKey(L"sub.key-1"),
          "合法自定义键名被接受。");
    Check(!IsValidCustomParameterKey(L"a=b") && !IsValidCustomParameterKey(L"[x]") &&
              !IsValidCustomParameterKey(L"") && !IsValidCustomParameterKey(std::wstring(65, L'a')),
          "含等号/方括号/空/过长的自定义键名被拒。");
    Check(IsTemplateWidgetSettingKey(L"cornerRadius", NativeWidgetPreset::GlassClock),
          "模板键被认成“本卡片会消费”。");
    Check(!IsTemplateWidgetSettingKey(L"myOwnKey", NativeWidgetPreset::GlassClock),
          "模板以外的键被认成“不消费”。");
    const auto webSettings = WidgetSettingsForPreset(NativeWidgetPreset::WebPanel);
    const auto* webUrl = FindWidgetSetting(webSettings, L"url");
    std::wstring settingError;
    Check(webUrl && NormalizeWidgetSettingValue(*webUrl, L"http://example.com", &settingError).empty() &&
              !settingError.empty(), "网页设置拒绕 http://。");
    settingError.clear();
    Check(webUrl && !NormalizeWidgetSettingValue(*webUrl, L"https://example.com", &settingError).empty() &&
              settingError.empty(), "网页设置接受 https://。");

    // 系统监控卡片遥测格式化与环形缓冲不变式:品牌清洗/单位格式化/历史滑窗/CPU 增量计算。
    Check(telemetry_detail::ShortenHardwareBrand(L"13th Gen Intel(R) Core(TM) i7-13700K CPU @ 3.40GHz") == L"i7-13700K",
          "Intel CPU 型号清洗去掉冗余前后缀。");
    Check(telemetry_detail::ShortenHardwareBrand(L"NVIDIA GeForce RTX 4070 SUPER") == L"RTX 4070 SUPER",
          "GPU 型号清洗保留核心代号。");
    Check(telemetry_detail::FormatGigabytes(3.24f) == L"3.2" &&
              telemetry_detail::FormatGigabytes(128.4f) == L"128",
          "GB 数值按量级选小数位。");
    Check(telemetry_detail::FormatByteRate(512.0f) == L"512B/s" &&
              telemetry_detail::FormatByteRate(2048.0f) == L"2.0K/s" &&
              telemetry_detail::FormatByteRate(5.5f * 1024.0f * 1024.0f) == L"5.5M/s",
          "网速单位随速率自适应切换 B/K/M。");
    Check(telemetry_detail::FormatUptimeShort(3661ULL) == L"01:01:01" &&
              telemetry_detail::FormatUptimeShort(90061ULL) == L"1d 01:01",
          "运行时长跨天格式化正确。");

    std::array<float, kTelemetryHistoryCapacity> ring{};
    std::size_t ringCount = 0;
    for (int i = 0; i < 30; ++i) {
        telemetry_detail::PushHistorySample(ring, ringCount, static_cast<float>(i * 4));
    }
    Check(ringCount == kTelemetryHistoryCapacity && ring[0] == 24.0f && ring[kTelemetryHistoryCapacity - 1] == 100.0f,
          "遥测历史环形窗按容量滑动并钳位到 100%。");

    float cpuPct = -1.0f;
    Check(telemetry_detail::ComputeCpuDeltaPercent(100, 200, 300, 150, 250, 350, &cpuPct) &&
              cpuPct > 49.0f && cpuPct < 51.0f,
          "CPU 增量占比按 busy/(kernel+user) 计算正确。");
    Check(!telemetry_detail::ComputeCpuDeltaPercent(200, 200, 200, 100, 200, 200, &cpuPct),
          "计数器回绕或倒退被安全拒绝。");

    // 本地长期记忆(WhaleMemoryStore):写分片 / 重建 MEMORY.md / 读 / 关键词检索 / 非法 slug 拒绝。
    {
        const std::filesystem::path memRoot =
            std::filesystem::temp_directory_path() / L"whaledesk-memory-contract-test";
        std::error_code ec;
        std::filesystem::remove_all(memRoot, ec);
        whaledesk::ai::WhaleMemoryStore memStore(memRoot);
        std::wstring memErr;
        Check(!whaledesk::ai::WhaleMemoryStore::IsValidSlug(L"Bad Slug!") &&
                  whaledesk::ai::WhaleMemoryStore::IsValidSlug(L"user-prefs_1"),
              "记忆 slug 校验拒绝空格与大写字符。");
        Check(memStore.Write(L"user", L"pc-specs", L"主机配置", L"RTX 3070 + Ryzen 5 3600",
                             L"双屏配置，主玩 Dota2。", &memErr) && memErr.empty(),
              "写入本地记忆分片并重建索引成功。");
        std::wstring readBack;
        Check(memStore.Read(L"pc-specs", &readBack, &memErr) &&
                  readBack.find(L"RTX 3070") != std::wstring::npos,
              "读取已写记忆分片内容一致。");
        const auto hits = memStore.Search(L"dota2");
        Check(hits.size() == 1 && hits[0].first.name == L"pc-specs",
              "记忆检索大小写不敏感命中分片。");
        const std::wstring idxPrompt = memStore.BuildIndexPrompt();
        Check(idxPrompt.find(L"<memory_index>") != std::wstring::npos &&
                  idxPrompt.find(L"pc-specs") != std::wstring::npos,
              "记忆索引摘要块可注入对话上下文。");
        std::filesystem::remove_all(memRoot, ec);
    }

    // NowPlaying 媒体控制按钮几何命中测试与动作注册表分发/回放/撤销契约。
    {
        const auto hidden = ComputeNowPlayingButtonLayout(100.0f, 60.0f, 0.5f);
        Check(!hidden.visible, "过小的 NowPlaying 卡片隐藏媒体控制按钮。");
        Check(NowPlayingControlAtPoint(100.0f, 60.0f, 50.0f, 30.0f, 0.5f) == NowPlayingControl::None,
              "隐藏状态下点击不命中任何媒体按钮。");

        const auto layout = ComputeNowPlayingButtonLayout(420.0f, 200.0f, 0.75f);
        Check(layout.visible, "正常尺寸的 NowPlaying 卡片显示三颗媒体控制按钮。");
        Check(NowPlayingControlAtPoint(420.0f, 200.0f, layout.prev.cx, layout.prev.cy, 0.75f) ==
                  NowPlayingControl::Previous,
              "命中上一首按钮。");
        Check(NowPlayingControlAtPoint(420.0f, 200.0f, layout.toggle.cx, layout.toggle.cy, 0.75f) ==
                  NowPlayingControl::PlayPause,
              "命中播放/暂停按钮。");
        Check(NowPlayingControlAtPoint(420.0f, 200.0f, layout.next.cx, layout.next.cy, 0.75f) ==
                  NowPlayingControl::Next,
              "命中下一首按钮。");
        Check(NowPlayingControlAtPoint(420.0f, 200.0f, 40.0f, 40.0f, 0.75f) == NowPlayingControl::None,
              "空白区域不命中媒体按钮。");

        WidgetActionRegistry mediaRegistry;
        for (const wchar_t* id : {kMediaPrevActionId, kMediaToggleActionId, kMediaNextActionId}) {
            WidgetActionDefinition def;
            def.id = id;
            def.targetProviderId = L"music";
            def.requiresWritePermission = true;
            def.idempotent = true;
            mediaRegistry.Register(std::move(def));
        }
        int mediaCalls = 0;
        auto mediaHandler = [&mediaCalls](const WidgetActionRequest&) {
            ++mediaCalls;
            return true;
        };
        WidgetActionRequest req;
        req.actionId = kMediaToggleActionId;
        req.targetId = L"now-playing-1";
        req.operationId = L"media-op-1";
        const auto m1 = mediaRegistry.Dispatch(req, mediaHandler);
        const auto m2 = mediaRegistry.Dispatch(req, mediaHandler);
        Check(m1.accepted && m1.succeeded && !m1.replayed && m2.replayed && mediaCalls == 1,
              "media.toggle 满足幂等派发与回放语义。");
        WidgetActionRequest revokedReq = req;
        revokedReq.operationId = L"media-op-2";
        const auto mRevoked = mediaRegistry.Dispatch(revokedReq, mediaHandler, true);
        Check(!mRevoked.accepted && mRevoked.code == L"Revoked" && mediaCalls == 1,
              "权限撤销时拒绝执行 media.toggle。");
    }

    if (g_failures != 0) {
        std::printf("\n失败 %d / %d\n", g_failures, g_checks);
        return 1;
    }
    std::printf("组件数据与动作契约:全部 %d 项检查通过\n", g_checks);
    return 0;
}
