#pragma once

#include <string>

#include "whaledesk/TodayTaskPresentation.h"
#include "whaledesk/WhaleContentDataBinding.h"
#include "whaledesk/WidgetDataActionContract.h"

namespace whaledesk::desktop {

class TodayTaskContentProvider {
public:
    // 内容 values(键名与历史一致)。内部先构造 ProviderSnapshot,再把它的 values 交出去 ——
    // 于是内容宿主、内容预览与原生卡片消费的是同一份结果,而不是三处各拼一遍。
    static bool Capture(content::ContentDataValues* values, std::wstring* error = nullptr);

    // 六态快照本身。observedAtUnixMs 取本次取数时刻;读不到时按 Failed 记录。
    static bool CaptureProviderSnapshot(ProviderSnapshot* snapshot, std::wstring* error = nullptr);

    static bool SelfTest();
};

} // namespace whaledesk::desktop
