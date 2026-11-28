#include "whaledesk/TodayTaskPresentation.h"

#include <algorithm>
#include <chrono>
#include <string>
#include <utility>

namespace whaledesk::desktop {
namespace {

void Put(content::ContentDataValues& values, std::wstring key, content::ContentDataValue value) {
    values.insert_or_assign(std::move(key), std::move(value));
}

// ToString 返回的是窄字符的状态名(日志与测试用)。内容 values 是宽字符,
// 这些名字全是 ASCII,逐字符提升即可 —— 不引入任何 locale 相关的转换。
std::wstring WidenAscii(const char* text) {
    std::wstring widened;
    for (const char* cursor = text; cursor && *cursor; ++cursor) {
        widened.push_back(static_cast<wchar_t>(static_cast<unsigned char>(*cursor)));
    }
    return widened;
}

std::int64_t ReadInt(const content::ContentDataValues& values, std::wstring_view key) {
    const auto found = values.find(std::wstring(key));
    if (found == values.end()) return 0;
    const auto* value = std::get_if<std::int64_t>(&found->second);
    return value ? *value : 0;
}

bool ReadBool(const content::ContentDataValues& values, std::wstring_view key) {
    const auto found = values.find(std::wstring(key));
    if (found == values.end()) return false;
    const auto* value = std::get_if<bool>(&found->second);
    return value ? *value : false;
}

std::wstring ReadText(const content::ContentDataValues& values, std::wstring_view key) {
    const auto found = values.find(std::wstring(key));
    if (found == values.end()) return {};
    const auto* value = std::get_if<std::wstring>(&found->second);
    return value ? *value : std::wstring{};
}

// 把快照的六态写进内容可绑定的 values。组件作者关心"现在能不能显示、为什么不能",
// 而不只是 available 一个布尔 —— 后者把空、离线、失败、撤销压成同一个 false。
void PublishProviderState(const ProviderSnapshot& snapshot, content::ContentDataValues& values) {
    Put(values, L"tasks.state", WidenAscii(ToString(snapshot.state)));
    Put(values, L"tasks.statusText", snapshot.statusText);
    Put(values, L"tasks.observedAtUnixMs", static_cast<std::int64_t>(snapshot.observedAtUnixMs));
}

void PublishTaskItems(const std::vector<TodayTaskItem>& items, content::ContentDataValues& values) {
    for (std::size_t i = 0; i < kTodayTaskVisibleSlots; ++i) {
        const bool present = i < items.size();
        const TodayTaskItem* item = present ? &items[i] : nullptr;
        const std::wstring prefix = L"tasks.item" + std::to_wstring(i) + L".";
        Put(values, prefix + L"present", present);
        Put(values, prefix + L"id", item ? item->id : std::wstring{});
        Put(values, prefix + L"title", item ? item->title : std::wstring{});
        Put(values, prefix + L"detail", item ? item->detail : std::wstring{});
        Put(values, prefix + L"completed", item ? item->completed : false);
        Put(values, prefix + L"marker",
            item ? (item->completed ? std::wstring(L"✓") : std::wstring(L"○")) : std::wstring{});
    }
}

} // namespace

TodayTaskCardModel BuildTodayTaskCardModel(const TodayTaskSnapshot& snapshot, std::size_t maxRows) {
    TodayTaskCardModel model;
    if (!snapshot.valid) {
        // 读不到就说读不到。这里不产生"3 项待办"—— 那是编一个用户没有的状态,
        // 而用户会以为自己的待办已经同步好了。
        model.valid = false;
        model.statusText = L"任务数据暂不可用";
        return model;
    }

    model.valid = true;
    model.total = snapshot.total;
    model.completed = snapshot.completed;
    model.pending = snapshot.pending;
    model.progress = snapshot.total == 0
                         ? 0.0f
                         : static_cast<float>(snapshot.completed) /
                               static_cast<float>(snapshot.total);
    model.statusText = snapshot.items.empty()
                           ? std::wstring(L"还没有今日待办")
                           : std::to_wstring(snapshot.total) + L" 项待办";

    model.rows.reserve(maxRows);
    for (std::size_t i = 0; i < maxRows && i < snapshot.items.size(); ++i) {
        const auto& item = snapshot.items[i];
        TodayTaskRow row;
        row.present = true;
        row.id = item.id;
        row.title = item.title;
        row.detail = item.detail;
        row.completed = item.completed;
        model.rows.push_back(std::move(row));
    }
    return model;
}

ProviderSnapshot BuildTodayTaskProviderSnapshot(const TodayTaskProviderInput& input) {
    ProviderSnapshot snapshot;
    snapshot.providerId = L"tasks";
    snapshot.generation = input.generation;
    snapshot.observedAtUnixMs = input.observedAtUnixMs;
    snapshot.validForMs = kTodayTaskValidForMs;

    if (!input.loaded) {
        // 离线与失败不是一回事:离线要用户去连网,失败要用户去修数据。合并成一个
        // "无数据"会让用户按错误的方向处理。
        if (input.failure == ProviderFailureKind::Unreachable) {
            snapshot.state = ProviderState::Offline;
            snapshot.statusText = input.errorText.empty() ? L"今日待办服务连不上。" : input.errorText;
        } else {
            snapshot.state = ProviderState::Failed;
            snapshot.statusText = input.errorText.empty() ? L"任务数据暂不可用。" : input.errorText;
        }
        PublishProviderState(snapshot, snapshot.values);
        Put(snapshot.values, L"tasks.available", false);
        Put(snapshot.values, L"tasks.total", static_cast<std::int64_t>(0));
        Put(snapshot.values, L"tasks.completed", static_cast<std::int64_t>(0));
        Put(snapshot.values, L"tasks.pending", static_cast<std::int64_t>(0));
        Put(snapshot.values, L"tasks.progressText", snapshot.statusText);
        Put(snapshot.values, L"tasks.emptyText", snapshot.statusText);
        Put(snapshot.values, L"tasks.overflowText", std::wstring{});
        PublishTaskItems({}, snapshot.values);
        return snapshot;
    }

    // 空是"问过了,确实没有"—— 它是可用状态,必须显示成空态,而不是错误。
    snapshot.state = input.items.empty() ? ProviderState::Empty : ProviderState::Available;
    const std::size_t total = input.items.size();
    std::size_t completed = 0;
    for (const auto& item : input.items) {
        if (item.completed) ++completed;
    }
    snapshot.statusText = input.items.empty()
                              ? std::wstring(L"还没有今日待办")
                              : std::to_wstring(total) + L" 项待办";

    PublishProviderState(snapshot, snapshot.values);
    Put(snapshot.values, L"tasks.available", true);
    Put(snapshot.values, L"tasks.total", static_cast<std::int64_t>(total));
    Put(snapshot.values, L"tasks.completed", static_cast<std::int64_t>(completed));
    Put(snapshot.values, L"tasks.pending", static_cast<std::int64_t>(total - completed));
    Put(snapshot.values, L"tasks.progressText",
        std::to_wstring(completed) + L" / " + std::to_wstring(total) + L" 完成");
    Put(snapshot.values, L"tasks.emptyText",
        input.items.empty() ? std::wstring(L"还没有今日待办") : std::wstring{});
    Put(snapshot.values, L"tasks.overflowText", TaskOverflowText(total, kTodayTaskVisibleSlots));
    PublishTaskItems(input.items, snapshot.values);
    return snapshot;
}

TodayTaskCardModel BuildTodayTaskCardModel(
    const ProviderSnapshot& snapshot, std::size_t maxRows, std::uint64_t nowUnixMs) {
    TodayTaskCardModel model;
    const ProviderSnapshotVerdict verdict = JudgeProviderSnapshot(snapshot, nowUnixMs);
    if (!verdict.usable) {
        // 原因来自快照自己的状态文案(过期时是"这份数据已过期"),不在这里重新编一句
        // "无数据"—— 那会把"过期"和"没有"重新合并。
        model.valid = false;
        model.statusText = verdict.reason.empty() ? std::wstring(L"任务数据暂不可用") : verdict.reason;
        return model;
    }

    model.valid = true;
    model.total = static_cast<std::size_t>(std::max<std::int64_t>(0, ReadInt(snapshot.values, L"tasks.total")));
    model.completed =
        static_cast<std::size_t>(std::max<std::int64_t>(0, ReadInt(snapshot.values, L"tasks.completed")));
    model.pending =
        static_cast<std::size_t>(std::max<std::int64_t>(0, ReadInt(snapshot.values, L"tasks.pending")));
    model.progress = model.total == 0
                         ? 0.0f
                         : static_cast<float>(model.completed) / static_cast<float>(model.total);
    model.statusText = snapshot.statusText;

    model.rows.reserve(maxRows);
    for (std::size_t i = 0; i < maxRows; ++i) {
        const std::wstring prefix = L"tasks.item" + std::to_wstring(i) + L".";
        if (!ReadBool(snapshot.values, prefix + L"present")) break;
        TodayTaskRow row;
        row.present = true;
        row.id = ReadText(snapshot.values, prefix + L"id");
        row.title = ReadText(snapshot.values, prefix + L"title");
        row.detail = ReadText(snapshot.values, prefix + L"detail");
        row.completed = ReadBool(snapshot.values, prefix + L"completed");
        model.rows.push_back(std::move(row));
    }
    return model;
}

std::wstring TaskOverflowText(std::size_t totalItems, std::size_t visibleSlots) {
    if (totalItems <= visibleSlots) return {};
    return L"还有 " + std::to_wstring(totalItems - visibleSlots) + L" 项";
}

std::uint64_t NowUnixMsForPresentation() noexcept {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::system_clock::now().time_since_epoch())
                                          .count());
}

WidgetActionResult CompleteTodayTaskThroughRegistry(
    const WidgetActionRegistry& registry,
    std::wstring_view taskId,
    std::wstring operationId,
    const std::function<bool(std::wstring_view)>& setCompleted,
    bool permissionRevoked) {
    WidgetActionRequest request;
    request.actionId = kTodayTaskCompleteActionId;
    request.targetId = std::wstring(taskId);
    request.operationId = std::move(operationId);
    request.args.emplace_back(L"completed", L"true");
    return registry.Dispatch(
        request,
        [&setCompleted](const WidgetActionRequest& accepted) {
            if (!setCompleted) return false;
            return setCompleted(accepted.targetId);
        },
        permissionRevoked);
}

float TodayTaskCardScale(float widthDip, float heightDip) noexcept {
    // 与 NativeWidgetCardScale 对 TodayTasks 的分支同一条公式:设计画布 430x520,
    // 取宽高各自缩放里的较小值,再夹在 0.55~3 之间。
    return std::clamp(std::min(std::max(1.0f, widthDip) / today_task_card_layout::kDesignWidth,
                               std::max(1.0f, heightDip) / today_task_card_layout::kDesignHeight),
                      today_task_card_layout::kScaleMin, today_task_card_layout::kScaleMax);
}

int TodayTaskRowAtPoint(float widthDip, float heightDip, float x, float y,
                        std::size_t rowCount) noexcept {
    const float s = TodayTaskCardScale(widthDip, heightDip);
    const float left = today_task_card_layout::kSideInset * s;
    const float right = widthDip - today_task_card_layout::kSideInset * s;
    if (x < left || x > right) return -1;

    for (std::size_t i = 0; i < rowCount; ++i) {
        const float top = today_task_card_layout::kFirstRowTop * s +
                          today_task_card_layout::kRowStride * s * static_cast<float>(i);
        // 与 painter 的 `if (y + 48*s > height - 12*s) break;` 同一判据:画不出来的行
        // 也不该可点,否则用户点的是空白。
        if (top + today_task_card_layout::kRowNeeds * s >
            heightDip - today_task_card_layout::kRowBottomGuard * s)
            return -1;
        const float bottom = top + today_task_card_layout::kRowHeight * s;
        if (y >= top && y <= bottom) return static_cast<int>(i);
    }
    return -1;
}

} // namespace whaledesk::desktop
