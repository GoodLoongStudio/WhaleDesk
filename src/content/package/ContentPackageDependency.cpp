#include "whaledesk/ContentPackageDependency.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace whaledesk::content {
namespace {

bool IsSpace(wchar_t ch) noexcept {
    return ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n';
}

std::wstring_view TrimView(std::wstring_view text) noexcept {
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end && IsSpace(text[begin])) {
        ++begin;
    }
    while (end > begin && IsSpace(text[end - 1])) {
        --end;
    }
    return text.substr(begin, end - begin);
}

std::wstring Trim(std::wstring_view text) {
    const std::wstring_view trimmed = TrimView(text);
    return std::wstring(trimmed);
}

int CompareVersions(const SemanticVersion& a, const SemanticVersion& b) noexcept {
    if (a.major != b.major) {
        return a.major < b.major ? -1 : 1;
    }
    if (a.minor != b.minor) {
        return a.minor < b.minor ? -1 : 1;
    }
    if (a.patch != b.patch) {
        return a.patch < b.patch ? -1 : 1;
    }
    return 0;
}

// 版本范围的语法类别。解析与求值分开,于是"看不懂这个范围"与"这个版本不满足它"
// 能在诊断里分开写 —— 作者要改的东西不一样。
enum class RangeKind {
    Any,      // `*` 或空
    Exact,    // `1.2.3`
    AtLeast,  // `>=1.2.0`
    Caret,    // `^1.2.0`
    Tilde,    // `~1.2.0`
};

struct ParsedRange {
    RangeKind kind{RangeKind::Any};
    SemanticVersion anchor{};
};

bool ParseVersionRange(std::wstring_view range, ParsedRange* out) noexcept {
    if (out == nullptr) {
        return false;
    }
    const std::wstring_view spec = TrimView(range);
    if (spec.empty() || spec == L"*") {
        out->kind = RangeKind::Any;
        out->anchor = SemanticVersion{};
        return true;
    }

    RangeKind kind = RangeKind::Exact;
    std::wstring_view literal = spec;
    if (spec.size() >= 2 && spec[0] == L'>' && spec[1] == L'=') {
        kind = RangeKind::AtLeast;
        literal = spec.substr(2);
    } else if (spec[0] == L'^') {
        kind = RangeKind::Caret;
        literal = spec.substr(1);
    } else if (spec[0] == L'~') {
        kind = RangeKind::Tilde;
        literal = spec.substr(1);
    }
    // 其余前缀(`>1.2.3`、`<=1.0.0`、`=1.2.3` 等)本轮不支持:交给下面的版本解析
    // 去失败,失败方向是"不满足"。写一个 1.2.3 之外的前缀是作者的错误,不是我们的
    // 自由 —— 悄悄当成任意版本会让范围形同虚设。

    SemanticVersion anchor;
    if (!ParseSemanticVersion(literal, &anchor)) {
        return false;
    }
    out->kind = kind;
    out->anchor = anchor;
    return true;
}

bool RangeSatisfied(const ParsedRange& parsed, const SemanticVersion& version) noexcept {
    switch (parsed.kind) {
    case RangeKind::Any:
        return true;
    case RangeKind::Exact:
        return CompareVersions(version, parsed.anchor) == 0;
    case RangeKind::AtLeast:
        return CompareVersions(version, parsed.anchor) >= 0;
    case RangeKind::Caret: {
        if (CompareVersions(version, parsed.anchor) < 0) {
            return false;
        }
        if (parsed.anchor.major != 0) {
            return version.major == parsed.anchor.major;
        }
        if (parsed.anchor.minor != 0) {
            return version.major == 0 && version.minor == parsed.anchor.minor;
        }
        // ^0.0.3 只接受 0.0.3 本身:0.0.x 里每一次 patch 都可能是破坏性变更。
        return version.major == 0 && version.minor == 0 && version.patch == parsed.anchor.patch;
    }
    case RangeKind::Tilde:
        return CompareVersions(version, parsed.anchor) >= 0 && version.major == parsed.anchor.major &&
               version.minor == parsed.anchor.minor;
    }
    return false;
}

enum class RangeVerdict {
    Satisfied,
    Unsatisfied,
    Unsupported,  // 版本或范围本身读不出来
};

RangeVerdict EvaluateRange(std::wstring_view version, std::wstring_view range) noexcept {
    SemanticVersion have;
    if (!ParseSemanticVersion(version, &have)) {
        return RangeVerdict::Unsupported;
    }
    ParsedRange parsed;
    if (!ParseVersionRange(range, &parsed)) {
        return RangeVerdict::Unsupported;
    }
    return RangeSatisfied(parsed, have) ? RangeVerdict::Satisfied : RangeVerdict::Unsatisfied;
}

// ---- 快照摘要 ---------------------------------------------------------------
//
// FNV-1a 64。选它是因为它只有三行、没有依赖、跨平台结果一致 —— 摘要要跨进程比较,
// 引入第三方哈希库会把"一致性"变成那家库的兼容性承诺。
constexpr std::uint64_t kFnvOffsetBasis = 1469598103934665603ull;
constexpr std::uint64_t kFnvPrime = 1099511628211ull;

// 逐码元喂入。刻意按 32 位小端展开而不是按 sizeof(wchar_t):Windows 的 wchar_t 是
// 2 字节、其它平台是 4 字节,若按 sizeof 喂,同一个字符串在两端会得到两个摘要 ——
// 而"同输入同摘要"正是它唯一的用途。
void HashAppend(std::uint64_t* hash, std::wstring_view text) noexcept {
    for (wchar_t ch : text) {
        const std::uint32_t unit = static_cast<std::uint32_t>(ch);
        for (int shift = 0; shift < 32; shift += 8) {
            *hash ^= static_cast<std::uint64_t>((unit >> shift) & 0xFFu);
            *hash *= kFnvPrime;
        }
    }
    // 段分隔:没有它,`"ab" + "c"` 与 `"a" + "bc"` 摘要相同。
    *hash ^= 0xFFull;
    *hash *= kFnvPrime;
}

std::wstring ToHex(std::uint64_t value) {
    static constexpr wchar_t kDigits[] = L"0123456789abcdef";
    std::wstring out(16, L'0');
    for (int i = 15; i >= 0; --i) {
        out[static_cast<std::size_t>(i)] = kDigits[value & 0xFull];
        value >>= 4;
    }
    return out;
}

// 把 `a -> b -> c -> a` 归一到"字典序最小的 id 起头"。同一个环从不同入边发现时
// 起点不同,不归一化就会报三遍同一个环,而作者会以为有三个环。
std::wstring NormalizeCycle(const std::vector<std::wstring>& loop) {
    if (loop.size() < 2) {
        return std::wstring();
    }
    std::vector<std::wstring> nodes(loop.begin(), loop.end() - 1);  // 去掉重复的收尾节点
    if (nodes.empty()) {
        return std::wstring();
    }
    std::size_t first = 0;
    for (std::size_t i = 1; i < nodes.size(); ++i) {
        if (nodes[i] < nodes[first]) {
            first = i;
        }
    }
    std::wstring text;
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        if (i != 0) {
            text += L" -> ";
        }
        text += nodes[(first + i) % nodes.size()];
    }
    text += L" -> ";
    text += nodes[first];
    return text;
}

} // namespace

bool ParseSemanticVersion(std::wstring_view text, SemanticVersion* out) noexcept {
    if (out == nullptr) {
        return false;
    }
    std::wstring_view core = TrimView(text);
    // 预发布/构建元数据整体丢弃:本轮只比数字三元组。这是**已知的简化** ——
    // `1.2.3-beta` 在本实现里等于 `1.2.3`,而 semver 里它更小。
    const std::size_t cut = core.find_first_of(L"-+");
    if (cut != std::wstring_view::npos) {
        core = core.substr(0, cut);
    }
    if (core.empty()) {
        return false;
    }

    std::uint32_t parts[3] = {0u, 0u, 0u};
    int count = 0;
    std::size_t start = 0;
    while (true) {
        const std::size_t dot = core.find(L'.', start);
        const std::wstring_view piece =
            dot == std::wstring_view::npos ? core.substr(start) : core.substr(start, dot - start);
        if (count >= 3 || piece.empty()) {
            return false;
        }
        std::uint64_t value = 0;
        for (wchar_t ch : piece) {
            if (ch < L'0' || ch > L'9') {
                return false;
            }
            value = value * 10ull + static_cast<std::uint64_t>(ch - L'0');
            if (value > 0xFFFFFFFFull) {
                return false;
            }
        }
        parts[count++] = static_cast<std::uint32_t>(value);
        if (dot == std::wstring_view::npos) {
            break;
        }
        start = dot + 1;
    }
    if (count == 0) {
        return false;
    }
    // 缺的段按 0 补齐:`1.2` 等于 `1.2.0`。
    out->major = parts[0];
    out->minor = parts[1];
    out->patch = parts[2];
    return true;
}

bool SatisfiesVersionRange(std::wstring_view version, std::wstring_view range) noexcept {
    return EvaluateRange(version, range) == RangeVerdict::Satisfied;
}

std::wstring DependencySnapshotDigest(const ContentPackageDependencySnapshot& snapshot) {
    std::uint64_t hash = kFnvOffsetBasis;
    // 域分隔:`"snapshot/1"` 让本摘要与未来的其它摘要不会撞在同一段字节上。
    HashAppend(&hash, L"snapshot/1");
    HashAppend(&hash, snapshot.packageId);
    HashAppend(&hash, snapshot.version);
    HashAppend(&hash, snapshot.digest);
    for (const PackageDependency& dependency : snapshot.dependencies) {
        HashAppend(&hash, dependency.id);
        HashAppend(&hash, dependency.versionRange);
    }
    return ToHex(hash);
}

std::wstring DependencySnapshotDigest(const std::vector<ContentPackageDependencySnapshot>& snapshots) {
    // 先按 id 排序:同一组包交进来的顺序不同,不该是两个摘要。
    std::vector<std::pair<std::wstring, std::wstring>> entries;
    entries.reserve(snapshots.size());
    for (const ContentPackageDependencySnapshot& snapshot : snapshots) {
        entries.emplace_back(snapshot.packageId, DependencySnapshotDigest(snapshot));
    }
    std::sort(entries.begin(), entries.end());

    std::uint64_t hash = kFnvOffsetBasis;
    HashAppend(&hash, L"snapshotset/1");
    for (const auto& entry : entries) {
        HashAppend(&hash, entry.first);
        HashAppend(&hash, entry.second);
    }
    return ToHex(hash);
}

DependencyResolutionResult ContentPackageDependencyResolver::Resolve(
    const ContentPackageDependencySnapshot& root,
    const std::vector<AvailablePackage>& available) {
    const std::vector<ContentPackageDependencySnapshot> snapshots{root};
    return ResolveSnapshotSet(snapshots, std::wstring_view(root.packageId), available);
}

DependencyResolutionResult ContentPackageDependencyResolver::ResolveSnapshotSet(
    const std::vector<ContentPackageDependencySnapshot>& snapshots,
    std::wstring_view rootId,
    const std::vector<AvailablePackage>& available) {
    DependencyResolutionResult result;

    const std::wstring root = Trim(rootId);
    if (root.empty()) {
        result.versionConflicts.emplace_back(L"根包 id 为空:没有身份就没有可解析的依赖图");
        return result;
    }

    // ---- 输入索引 ----
    std::map<std::wstring, const ContentPackageDependencySnapshot*> byId;
    for (const ContentPackageDependencySnapshot& snapshot : snapshots) {
        const std::wstring id = Trim(snapshot.packageId);
        if (id.empty()) {
            result.versionConflicts.emplace_back(L"有一份快照没有 packageId:它无法被任何依赖引用");
            continue;
        }
        if (byId.find(id) != byId.end()) {
            result.versionConflicts.emplace_back(
                L"包 " + id + L" 有两份快照:同一身份不能有两个依赖声明,解析器不知道信哪一份");
            continue;
        }
        byId.emplace(id, &snapshot);
    }

    std::map<std::wstring, std::vector<const AvailablePackage*>> candidatesById;
    for (const AvailablePackage& candidate : available) {
        const std::wstring id = Trim(candidate.id);
        if (id.empty()) {
            continue;
        }
        candidatesById[id].push_back(&candidate);
    }

    if (byId.find(root) == byId.end()) {
        result.versionConflicts.emplace_back(L"根包 " + root +
                                             L" 没有对应快照:解析器不回查磁盘,拿不到它的依赖声明");
        return result;
    }

    // ---- DFS:环检测 + 拓扑序 ----
    // 0/缺省 未访问、1 在栈上、2 已完成。用 std::map 而不是哈希表,是为了让任何
    // 依赖遍历顺序都稳定 —— 一个每次跑出不同拓扑序的解析器没法被断言钉住。
    std::map<std::wstring, int> state;
    std::vector<std::wstring> stack;
    std::set<std::wstring> reportedCycles;
    std::set<std::wstring> reportedMissing;
    std::set<std::wstring> alreadyOrdered;

    std::function<void(const std::wstring&)> visit = [&](const std::wstring& id) {
        state[id] = 1;
        stack.push_back(id);

        const auto found = byId.find(id);
        if (found != byId.end()) {
            const ContentPackageDependencySnapshot& snapshot = *found->second;
            // 同一份快照里同一个 id 只能声明一次:两份范围可能互不相容,而"取交集"
            // 是本轮不该偷偷做的决定 —— 作者该写的是一条能表达他真实意图的范围。
            std::map<std::wstring, std::wstring> declaredInThisPackage;
            for (const PackageDependency& dependency : snapshot.dependencies) {
                const std::wstring depId = Trim(dependency.id);
                const std::wstring range = Trim(dependency.versionRange);
                if (depId.empty()) {
                    result.versionConflicts.emplace_back(L"包 " + id + L" 有一条依赖没写 id");
                    continue;
                }
                const auto previous = declaredInThisPackage.find(depId);
                if (previous != declaredInThisPackage.end()) {
                    result.versionConflicts.emplace_back(
                        L"包 " + id + L" 把依赖 " + depId + L" 声明了两次('" + previous->second +
                        L"' 与 '" + range + L"'):一条依赖只能有一条范围");
                    continue;
                }
                declaredInThisPackage.emplace(depId, range);

                // 候选校验。候选表是"这个版本存在"的唯一权威:快照说依赖 x,而候选里
                // 没有 x,那就是缺失 —— 快照不自己宣称别处有什么。
                const auto candidates = candidatesById.find(depId);
                if (candidates == candidatesById.end() || candidates->second.empty()) {
                    if (reportedMissing.insert(depId).second) {
                        result.missing.push_back(depId);
                    }
                } else {
                    bool satisfied = false;
                    std::wstring availableVersions;
                    for (const AvailablePackage* candidate : candidates->second) {
                        if (!availableVersions.empty()) {
                            availableVersions += L", ";
                        }
                        availableVersions += candidate->version;
                        if (EvaluateRange(candidate->version, range) == RangeVerdict::Satisfied) {
                            satisfied = true;
                            break;
                        }
                    }
                    if (!satisfied) {
                        ParsedRange parsed;
                        std::wstring message = L"包 " + id + L" 依赖 " + depId + L" 的范围 '" + range + L"'";
                        if (!ParseVersionRange(range, &parsed)) {
                            message += L" 看不懂:只支持 *, 精确版本, >=, ^, ~";
                        } else {
                            message += L" 不被任何可用版本满足(可用:" + availableVersions + L")";
                        }
                        result.versionConflicts.push_back(std::move(message));
                    }
                }

                // 环检测与向下递归。即使这个依赖版本对不上也继续往下走:作者一次要修
                // 的问题常常不止一个,漏报一个环并不会让他更快修好。
                const auto depState = state.find(depId);
                if (depState != state.end() && depState->second == 1) {
                    const auto loopStart = std::find(stack.begin(), stack.end(), depId);
                    std::vector<std::wstring> loop(loopStart, stack.end());
                    loop.push_back(depId);
                    const std::wstring text = NormalizeCycle(loop);
                    if (!text.empty() && reportedCycles.insert(text).second) {
                        result.cycles.push_back(text);
                    }
                    continue;
                }
                if (depState != state.end() && depState->second == 2) {
                    continue;
                }
                visit(depId);
            }
        }

        stack.pop_back();
        state[id] = 2;
        // 后序:依赖先进 order,需要它的包后进。根包因此落在最后 —— 这正是安装
        // 与初始化的顺序。
        if (alreadyOrdered.insert(id).second) {
            result.resolvedOrder.push_back(id);
        }
    };

    visit(root);

    result.ok = result.missing.empty() && result.versionConflicts.empty() && result.cycles.empty();
    if (!result.ok) {
        // 失败时不留半份顺序:拿半份拓扑序去装东西,比"没算出来"危险得多。
        result.resolvedOrder.clear();
    }
    return result;
}

} // namespace whaledesk::content
