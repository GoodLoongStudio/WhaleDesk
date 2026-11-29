#pragma once

// CAP-03:跨包依赖的快照与解析。
//
// 背景:在此之前**没有任何跨包依赖设施**。清单里只有 schema/id/name/author/version/kind/
// runtime/entry/parameters/preview/capabilities,没有 dependencies[];`WhaleAssetDatabase`
// 里的 dependents 是"包内资产被谁引用",`WhaleCapabilityCatalog` 的 dependsOn 是"能力之间
// 的依赖"—— 两者都不是"这个包需要另一个包"。于是"我的壁纸用了公共天气组件"这件事无处
// 声明:作者要么把组件复制一份进包(两份字节、两个身份),要么在文档里写一句注释,
// 而加载器对这两种做法都无话可说。
//
// 这份设施只做**解析**这一件事,而且只吃内存结构:
//   · 不进文件系统 —— 快照由调用方从磁盘/安装记录里固化好再交进来;
//   · 不调用 Install/Uninstall —— "缺就装"是安装器的决定,不是解析器的;
//   · 不 include Windows 头 —— 于是这些规则在本机就能真验,而不用等一轮 90 秒的 Windows CI。
//
// 为什么要有"快照"这个中间物:依赖解析如果每次现读磁盘,那么"这次解析看到的版本集合"
// 与"上一次看到的"没有任何可比较的身份。安装/回滚要回答的恰恰是"我上一次是按哪一组
// 版本算通过的",这要求把输入钉死成一份可以用摘要互相区分的记录。快照就是那份记录,
// `DependencySnapshotDigest` 给它一个稳定的十六进制身份。
//
// 判定之所以是"三类问题分开报"(缺失 / 版本冲突 / 环)而不是一个 false:这三类错要作者
// 做的事完全不同 —— 缺失要么换包要么补装,版本冲突要么放宽范围要么升级,环只能改依赖
// 结构。把它们折成一个"解析失败",作者就得自己去猜。
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace whaledesk::content {

// 版本三元组。只比数字段,预发布标记(如 `1.2.3-beta.1`)在比较时被忽略 —— 见
// `ParseSemanticVersion` 的注释,这是一个**已知的简化**,不是疏漏。
struct SemanticVersion {
    std::uint32_t major{0};
    std::uint32_t minor{0};
    std::uint32_t patch{0};
};

// 解析 `1.2.3` 形态的版本。缺的段按 0 补(`1.2` 等于是 `1.2.0`),多于三段、空段、
// 非数字都算解析失败。预发布/构建元数据(`-beta.1`、`+build.7`)整体丢弃:本轮只
// 需要"同 major 兼容"这个粒度,而把预发布顺序也实现对是另一件事,写一半比不写更糟
// —— 调用方会以为它懂 1.2.3-beta < 1.2.3。
bool ParseSemanticVersion(std::wstring_view text, SemanticVersion* out) noexcept;

// 版本范围求值。支持五种写法,覆盖本轮声明的最小集合:
//   `*` 或空串   任意版本(空串当成"作者没写范围",与 `*` 同义;两者都在文档里写明)
//   `1.2.3`      精确相等
//   `>=1.2.0`    大于等于
//   `^1.2.0`     caret:同 major 且不小于 1.2.0(`0.x` 按惯例收紧,见下)
//   `~1.2.0`     tilde:同 major 同 minor 且不小于 1.2.0
//
// caret 对 `0.x` 收紧到同 minor(`^0.2.1` 不接受 `0.3.0`),`0.0.x` 收紧到同 patch:
// 0.x 的每一次 minor 都可能是不兼容变更,按"同 major"放开会让最不该自动兼容的一段
// 变成最宽松的一段。
//
// 看不懂的范围返回 false —— 失败方向是"不满足",不是"放行"。一个拼错的 `>=1.2` 若被
// 当成任意版本,解析就永远绿,而作者以为他限定了什么。
bool SatisfiesVersionRange(std::wstring_view version, std::wstring_view range) noexcept;

// 一条依赖声明。`versionRange` 为空等价于 `*`(见上)。
struct PackageDependency {
    std::wstring id;
    std::wstring versionRange;
};

// 解析时的候选:当前可用的某个包版本。`digest` 不参与版本比较,它是身份 —— 两个包
// 可以有同一个版本号而内容不同(重新发布),摘要让"同版本、不同内容"这件事看得出来。
struct AvailablePackage {
    std::wstring id;
    std::wstring version;
    std::wstring digest;
};

// 一个包的依赖快照:它是谁(身份),以及它声明需要谁。
// 这份结构是**固化**的输入 —— 解析器不回查磁盘,只信这里写的东西。
struct ContentPackageDependencySnapshot {
    std::wstring packageId;
    std::wstring version;
    std::wstring digest;
    std::vector<PackageDependency> dependencies;
};

// 解析结果。三类问题各占一个字段,`ok` 只是三者的合取。
struct DependencyResolutionResult {
    bool ok{false};
    // 声明了、但候选里根本没有这个 id 的包。元素是包 id。
    std::vector<std::wstring> missing;
    // 有候选、但对不上范围的依赖;以及重名声明。元素是可读诊断(含 id 与原因),
    // 因为"1.2.0 不满足 ^2.0.0"和"^1.0.0 与 ~1.2.0 同时声明"要改的东西不一样。
    std::vector<std::wstring> versionConflicts;
    // 环。元素形如 `a -> b -> a`,已按字典序最小的 id 起头归一化,同一个环只报一次。
    std::vector<std::wstring> cycles;
    // 安装/加载顺序:每个依赖都排在需要它的包之前,根包在最后。
    // **仅在 ok 为 true 时有意义**;失败时这里一律为空 —— 半份拓扑序拿去装东西,
    // 比明确说"没算出来"危险得多。
    std::vector<std::wstring> resolvedOrder;
};

// 快照摘要。稳定(同一输入永远同一串)、无第三方依赖(FNV-1a 64),覆盖包身份、
// 版本、内容摘要与**全部依赖声明及其顺序**。用途:记录"上一次是按哪一组输入算通过的",
// 以及在安装/回滚前后判断"依赖这一块到底变没变"。
std::wstring DependencySnapshotDigest(const ContentPackageDependencySnapshot& snapshot);

// 一组快照的摘要:按 id 排序后再算,于是"同一组包的顺序不同"不是变化。
std::wstring DependencySnapshotDigest(const std::vector<ContentPackageDependencySnapshot>& snapshots);

// 依赖解析器。纯逻辑:输入是内存里的快照与候选表,输出是判定。
class ContentPackageDependencyResolver {
public:
    ContentPackageDependencyResolver() = delete;

    // 单快照解析:回答"根包这一层需要的包在不在、版本对不对、有没有把自己列成依赖"。
    //
    // 它**答不出传递依赖与真正的环**:只拿到根包的快照时,解析器不知道 A 依赖谁 ——
    // 这不是缺陷,是输入本来就没有那份信息。要拿到完整的拓扑序与环,用下面的集合版本。
    static DependencyResolutionResult Resolve(const ContentPackageDependencySnapshot& root,
                                              const std::vector<AvailablePackage>& available);

    // 快照集合解析:根 + 它可能用到的包的快照一起给。传递依赖、环、拓扑序在这里才有
    // 输入可用。根之外的快照缺了不算错(那个包就是叶子),它只是把自己的依赖说清楚。
    //
    // 候选表 `available` 是**唯一**的"这个版本存在"的权威:快照说"我依赖 x",
    // 而候选里没有 x,就是缺失。根包自己不要求在候选里(它正在被解析,还没装)。
    static DependencyResolutionResult ResolveSnapshotSet(
        const std::vector<ContentPackageDependencySnapshot>& snapshots,
        std::wstring_view rootId,
        const std::vector<AvailablePackage>& available);
};

} // namespace whaledesk::content
