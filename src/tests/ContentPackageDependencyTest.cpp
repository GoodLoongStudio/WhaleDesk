// CAP-03:跨包依赖的快照与解析。
//
// 这个文件要钉住的是**判定**,不是"跑通一次":在此之前清单里根本没有 dependencies[],
// 于是"缺依赖"与"版本对不上"这两件事在产品里从来没有过任何答案。一份永远不会说不的
// 解析器与一份好解析器,在通过的那一刻长得一模一样 —— 所以本文件开头先做反空洞自检:
// 明知有问题的输入(自依赖、缺依赖、版本不满足)必须判红,而合法输入必须判绿。
//
// 判据按"作者要改的东西"分组:缺依赖 / 版本冲突 / 环,三类分开断言。把它们折成一个
// "解析失败"会让作者自己去猜要换包、放宽范围还是改结构。
#include "whaledesk/ContentPackageDependency.h"

#include <cstdio>
#include <string>
#include <vector>

namespace whaledesk::content {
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

AvailablePackage MakeAvailable(const std::wstring& id, const std::wstring& version) {
    AvailablePackage package;
    package.id = id;
    package.version = version;
    package.digest = L"sha256:" + id + L"@" + version;
    return package;
}

bool Contains(const std::wstring& text, const std::wstring& needle) {
    return text.find(needle) != std::wstring::npos;
}

bool ContainsAny(const std::vector<std::wstring>& list, const std::wstring& needle) {
    for (const std::wstring& item : list) {
        if (Contains(item, needle)) {
            return true;
        }
    }
    return false;
}

// 反空洞自检:三份**明知有问题**的输入必须判红,一份合法输入必须判绿。
// 少了后一半,"永远返回 false"也能通过前一半。
bool ResolverJudgesKnownBadInputsRed() {
    const std::vector<AvailablePackage> available{
        MakeAvailable(L"com.x.self", L"1.0.0"),
        MakeAvailable(L"com.x.lib", L"1.5.0"),
    };

    // 1. 自依赖:一个包把自己列成依赖,拓扑序不存在。
    ContentPackageDependencySnapshot self;
    self.packageId = L"com.x.self";
    self.version = L"1.0.0";
    self.dependencies.push_back(PackageDependency{L"com.x.self", L"*"});
    if (ContentPackageDependencyResolver::Resolve(self, available).ok) {
        std::printf("      自依赖被判成 ok\n");
        return false;
    }

    // 2. 缺失:依赖了一个候选表里根本没有的包。
    ContentPackageDependencySnapshot absent;
    absent.packageId = L"com.x.app";
    absent.version = L"1.0.0";
    absent.dependencies.push_back(PackageDependency{L"com.x.nope", L"*"});
    if (ContentPackageDependencyResolver::Resolve(absent, available).ok) {
        std::printf("      缺依赖被判成 ok\n");
        return false;
    }

    // 3. 版本不满足:有 1.5.0,但要 ^2.0.0。
    ContentPackageDependencySnapshot tooOld;
    tooOld.packageId = L"com.x.app";
    tooOld.version = L"1.0.0";
    tooOld.dependencies.push_back(PackageDependency{L"com.x.lib", L"^2.0.0"});
    if (ContentPackageDependencyResolver::Resolve(tooOld, available).ok) {
        std::printf("      版本不满足被判成 ok\n");
        return false;
    }

    // 4. 对照:合法输入必须判绿。没有这一条,上面三条对"永远返回 false"也成立。
    ContentPackageDependencySnapshot good;
    good.packageId = L"com.x.app";
    good.version = L"1.0.0";
    good.dependencies.push_back(PackageDependency{L"com.x.lib", L"^1.0.0"});
    if (!ContentPackageDependencyResolver::Resolve(good, available).ok) {
        std::printf("      合法输入被判成红\n");
        return false;
    }
    return true;
}

} // namespace
} // namespace whaledesk::content

int wmain() {
    using namespace whaledesk::content;

    if (!ResolverJudgesKnownBadInputsRed()) {
        std::printf("\n[FAIL] 反空洞自检没通过:解析器对明知有问题的输入放行(或对合法输入说不)\n");
        return 1;
    }
    std::printf("  [PASS] 反空洞自检:自依赖/缺依赖/版本不满足都判红,合法输入判绿\n");
    ++g_checks;

    // ---- 1. 版本解析 ----
    {
        SemanticVersion parsed;
        Check(ParseSemanticVersion(L"1.2.3", &parsed) && parsed.major == 1 && parsed.minor == 2 &&
                  parsed.patch == 3,
              "1.2.3 解成 1/2/3");
        Check(ParseSemanticVersion(L"1.2", &parsed) && parsed.minor == 2 && parsed.patch == 0,
              "1.2 的 patch 补 0");
        Check(ParseSemanticVersion(L"7", &parsed) && parsed.major == 7 && parsed.minor == 0,
              "7 的 minor/patch 补 0");
        Check(ParseSemanticVersion(L" 1.2.3 ", &parsed) && parsed.patch == 3, "两端空白被忽略");
        Check(ParseSemanticVersion(L"1.2.3-beta.1", &parsed) && parsed.patch == 3,
              "预发布标签被丢弃(已知简化)");
        Check(!ParseSemanticVersion(L"1.2.3.4", &parsed), "四段版本被拒");
        Check(!ParseSemanticVersion(L"1..3", &parsed), "空段被拒");
        Check(!ParseSemanticVersion(L"1.2.x", &parsed), "非数字段被拒");
        Check(!ParseSemanticVersion(L"", &parsed), "空串被拒");
        Check(!ParseSemanticVersion(L"1.2.3", nullptr), "空出参被拒而不是崩");
    }

    // ---- 2. 版本范围的五种写法与各自边界 ----
    {
        // `*` 与空串:任意版本,包括比 anchor 低的。
        Check(SatisfiesVersionRange(L"0.0.1", L"*"), "* 接受任意版本");
        Check(SatisfiesVersionRange(L"9.9.9", L"*"), "* 接受更高的版本");
        Check(SatisfiesVersionRange(L"1.2.3", L""), "空范围等价于 *(作者没写范围)");
        Check(SatisfiesVersionRange(L"1.2.3", L"  *  "), "范围两端的空白被忽略");

        // 精确:只认相等,多一个 patch 就不认。
        Check(SatisfiesVersionRange(L"1.2.3", L"1.2.3"), "精确版本接受自己");
        Check(!SatisfiesVersionRange(L"1.2.4", L"1.2.3"), "精确版本拒绝高一个 patch");
        Check(!SatisfiesVersionRange(L"1.2.2", L"1.2.3"), "精确版本拒绝低一个 patch");
        Check(SatisfiesVersionRange(L"1.2", L"1.2.0"), "缺段版本按补 0 相等");

        // `>=`:下界含等号。
        Check(SatisfiesVersionRange(L"1.2.0", L">=1.2.0"), ">= 接受边界本身");
        Check(SatisfiesVersionRange(L"1.2.1", L">=1.2.0"), ">= 接受更高的 patch");
        Check(SatisfiesVersionRange(L"3.0.0", L">=1.2.0"), ">= 接受更高的 major");
        Check(!SatisfiesVersionRange(L"1.1.9", L">=1.2.0"), ">= 拒绝更低的 patch");
        Check(!SatisfiesVersionRange(L"1.1.0", L">=1.2.0"), ">= 拒绝更低的 minor");
        Check(SatisfiesVersionRange(L"1.5.0", L">=1.5"), ">=1.5 读得出来(缺段补 0),不是拼错");

        // `^`:同 major,下界含等号;0.x 收紧。
        Check(SatisfiesVersionRange(L"1.2.0", L"^1.2.0"), "^ 接受边界本身");
        Check(SatisfiesVersionRange(L"1.9.9", L"^1.2.0"), "^ 接受同 major 的更高 minor");
        Check(!SatisfiesVersionRange(L"2.0.0", L"^1.2.0"), "^ 拒绝下一个 major");
        Check(!SatisfiesVersionRange(L"1.1.9", L"^1.2.0"), "^ 拒绝更低的版本");
        Check(SatisfiesVersionRange(L"0.2.9", L"^0.2.1"), "^0.2.1 接受 0.2.9(同 minor)");
        Check(!SatisfiesVersionRange(L"0.3.0", L"^0.2.1"), "^0.2.1 拒绝 0.3.0(0.x 的 minor 不兼容)");
        Check(SatisfiesVersionRange(L"0.0.3", L"^0.0.3"), "^0.0.3 接受自己");
        Check(!SatisfiesVersionRange(L"0.0.4", L"^0.0.3"), "^0.0.3 拒绝 0.0.4(0.0.x 的 patch 不兼容)");

        // `~`:同 major 同 minor,下界含等号。
        Check(SatisfiesVersionRange(L"1.2.0", L"~1.2.0"), "~ 接受边界本身");
        Check(SatisfiesVersionRange(L"1.2.9", L"~1.2.0"), "~ 接受同 minor 的更高 patch");
        Check(!SatisfiesVersionRange(L"1.3.0", L"~1.2.0"), "~ 拒绝下一个 minor");
        Check(!SatisfiesVersionRange(L"1.1.9", L"~1.2.0"), "~ 拒绝更低的版本");

        // 看不懂的范围必须走向"不满足":一个拼错的范围若被当成任意版本,范围就形同虚设。
        Check(!SatisfiesVersionRange(L"1.2.3", L">1.2.0"), "不支持的 > 前缀被判不满足");
        Check(!SatisfiesVersionRange(L"1.2.3", L"<=1.2.3"), "不支持的 <= 前缀被判不满足");
        Check(!SatisfiesVersionRange(L"1.2.3", L"latest"), "非版本字面量被判不满足");
        Check(!SatisfiesVersionRange(L"1.2.3", L"^"), "空 caret 被判不满足");
        Check(!SatisfiesVersionRange(L"abc", L"*"), "候选版本读不出来也算不满足");
    }

    // ---- 3. 合法依赖链:通过,并给出拓扑序(依赖在前,根包在后) ----
    {
        ContentPackageDependencySnapshot app;
        app.packageId = L"com.demo.app";
        app.version = L"1.0.0";
        app.dependencies.push_back(PackageDependency{L"com.demo.libb", L">=1.0.0"});

        ContentPackageDependencySnapshot libb;
        libb.packageId = L"com.demo.libb";
        libb.version = L"1.4.0";
        libb.dependencies.push_back(PackageDependency{L"com.demo.libc", L"^1.0.0"});

        ContentPackageDependencySnapshot libc;
        libc.packageId = L"com.demo.libc";
        libc.version = L"1.0.5";
        // 叶子:没有依赖,也不必有快照之外的候选之外的信息。

        const std::vector<AvailablePackage> available{
            MakeAvailable(L"com.demo.libb", L"1.4.0"),
            MakeAvailable(L"com.demo.libc", L"1.0.5"),
        };

        const DependencyResolutionResult result = ContentPackageDependencyResolver::ResolveSnapshotSet(
            std::vector<ContentPackageDependencySnapshot>{app, libb, libc}, L"com.demo.app", available);
        Check(result.ok, "合法依赖链通过");
        Check(result.missing.empty() && result.versionConflicts.empty() && result.cycles.empty(),
              "通过时三类问题全空");
        Check(result.resolvedOrder.size() == 3u, "拓扑序含三个包");
        if (result.resolvedOrder.size() == 3u) {
            Check(result.resolvedOrder[0] == L"com.demo.libc", "拓扑序第 1 位是被依赖最深的 libc");
            Check(result.resolvedOrder[1] == L"com.demo.libb", "拓扑序第 2 位是 libb");
            Check(result.resolvedOrder[2] == L"com.demo.app", "拓扑序最后是根包(装完依赖再装它)");
        }

        // 同一组输入重复解析必须给出同一份结果:解析器不缓存,结果只由输入决定。
        const DependencyResolutionResult again = ContentPackageDependencyResolver::ResolveSnapshotSet(
            std::vector<ContentPackageDependencySnapshot>{app, libb, libc}, L"com.demo.app", available);
        Check(again.ok && again.resolvedOrder == result.resolvedOrder, "重复解析给出同一份拓扑序");

        // 候选表里多出一堆不相干的包,不该改变结论。
        std::vector<AvailablePackage> noisy = available;
        noisy.push_back(MakeAvailable(L"com.demo.unused", L"0.1.0"));
        const DependencyResolutionResult withNoise = ContentPackageDependencyResolver::ResolveSnapshotSet(
            std::vector<ContentPackageDependencySnapshot>{app, libb, libc}, L"com.demo.app", noisy);
        Check(withNoise.ok && withNoise.resolvedOrder == result.resolvedOrder,
              "无关的候选不进入拓扑序");
    }

    // ---- 4. 单快照解析:根包这一层 ----
    {
        ContentPackageDependencySnapshot root;
        root.packageId = L"com.demo.root";
        root.version = L"2.0.0";
        root.digest = L"sha256:root";
        root.dependencies.push_back(PackageDependency{L"com.demo.a", L"~1.2.0"});
        root.dependencies.push_back(PackageDependency{L"com.demo.b", L"*"});

        const std::vector<AvailablePackage> available{
            MakeAvailable(L"com.demo.a", L"1.2.7"),
            MakeAvailable(L"com.demo.b", L"0.0.1"),
        };
        const DependencyResolutionResult result =
            ContentPackageDependencyResolver::Resolve(root, available);
        Check(result.ok, "单快照解析通过");
        Check(result.resolvedOrder.size() == 3u && result.resolvedOrder[0] == L"com.demo.a" &&
                  result.resolvedOrder[1] == L"com.demo.b" && result.resolvedOrder[2] == L"com.demo.root",
              "单快照的拓扑序按声明顺序排在根包之前");

        ContentPackageDependencySnapshot noDeps;
        noDeps.packageId = L"com.demo.leaf";
        noDeps.version = L"1.0.0";
        const DependencyResolutionResult leaf =
            ContentPackageDependencyResolver::Resolve(noDeps, available);
        Check(leaf.ok && leaf.resolvedOrder.size() == 1u &&
                  leaf.resolvedOrder[0] == L"com.demo.leaf",
              "没有依赖的包只把自己排进拓扑序");
    }

    // ---- 5. 缺依赖被点名 ----
    {
        ContentPackageDependencySnapshot root;
        root.packageId = L"com.demo.app";
        root.version = L"1.0.0";
        root.dependencies.push_back(PackageDependency{L"com.demo.present", L"*"});
        root.dependencies.push_back(PackageDependency{L"com.demo.absent", L"*"});

        const std::vector<AvailablePackage> available{MakeAvailable(L"com.demo.present", L"1.0.0")};
        const DependencyResolutionResult result =
            ContentPackageDependencyResolver::Resolve(root, available);
        Check(!result.ok, "缺依赖时不通过");
        Check(result.missing.size() == 1u, "缺失只报一次(有的话也只报那一个)");
        if (result.missing.size() == 1u) {
            Check(result.missing[0] == L"com.demo.absent", "缺失的包被点名");
        }
        Check(result.resolvedOrder.empty(), "失败时不给出半份拓扑序");
        Check(result.cycles.empty(), "缺依赖不是环");
    }

    // ---- 6. 版本不满足被点名(诊断里带 id 与范围,因为要改的东西不一样) ----
    {
        ContentPackageDependencySnapshot root;
        root.packageId = L"com.demo.app";
        root.version = L"1.0.0";
        root.dependencies.push_back(PackageDependency{L"com.demo.lib", L"^2.0.0"});

        const std::vector<AvailablePackage> available{
            MakeAvailable(L"com.demo.lib", L"1.5.0"),
            MakeAvailable(L"com.demo.lib", L"1.9.9"),
        };
        const DependencyResolutionResult result =
            ContentPackageDependencyResolver::Resolve(root, available);
        Check(!result.ok, "版本不满足时不通过");
        Check(result.missing.empty(), "包在,所以不算缺失");
        Check(result.versionConflicts.size() == 1u, "版本冲突报一条");
        if (result.versionConflicts.size() == 1u) {
            Check(Contains(result.versionConflicts[0], L"com.demo.lib"), "冲突诊断里带包 id");
            Check(Contains(result.versionConflicts[0], L"^2.0.0"), "冲突诊断里带声明的范围");
            Check(Contains(result.versionConflicts[0], L"1.5.0"), "冲突诊断里带可用版本");
        }

        // 看不懂的范围也要点名,且必须与"版本不够"区分开 —— 一个拼错的范围不是版本问题。
        ContentPackageDependencySnapshot typo;
        typo.packageId = L"com.demo.app";
        typo.version = L"1.0.0";
        // `>=1.5` 是**读得出来**的(缺段补 0),要真读不出来得让版本字面量非法。
        typo.dependencies.push_back(PackageDependency{L"com.demo.lib", L">=1.5.x"});
        const DependencyResolutionResult typoResult =
            ContentPackageDependencyResolver::Resolve(typo, available);
        Check(!typoResult.ok, "拼错的范围不通过");
        if (typoResult.versionConflicts.size() == 1u) {
            Check(Contains(typoResult.versionConflicts[0], L"看不懂"), "拼错的范围被标成看不懂");
        }
    }

    // ---- 7. 环被检测出来(含自依赖),且同一个环只报一次 ----
    {
        ContentPackageDependencySnapshot a;
        a.packageId = L"com.demo.a";
        a.version = L"1.0.0";
        a.dependencies.push_back(PackageDependency{L"com.demo.b", L"*"});
        ContentPackageDependencySnapshot b;
        b.packageId = L"com.demo.b";
        b.version = L"1.0.0";
        b.dependencies.push_back(PackageDependency{L"com.demo.c", L"*"});
        ContentPackageDependencySnapshot c;
        c.packageId = L"com.demo.c";
        c.version = L"1.0.0";
        c.dependencies.push_back(PackageDependency{L"com.demo.a", L"*"});

        const std::vector<AvailablePackage> available{
            MakeAvailable(L"com.demo.a", L"1.0.0"),
            MakeAvailable(L"com.demo.b", L"1.0.0"),
            MakeAvailable(L"com.demo.c", L"1.0.0"),
        };
        const DependencyResolutionResult result = ContentPackageDependencyResolver::ResolveSnapshotSet(
            std::vector<ContentPackageDependencySnapshot>{a, b, c}, L"com.demo.a", available);
        Check(!result.ok, "环时不通过");
        Check(result.cycles.size() == 1u, "三元环只报一次");
        if (result.cycles.size() == 1u) {
            Check(result.cycles[0] == L"com.demo.a -> com.demo.b -> com.demo.c -> com.demo.a",
                  "环按字典序最小 id 起头写出完整路径");
        }
        Check(result.resolvedOrder.empty(), "环存在时不给拓扑序");
        Check(result.missing.empty() && result.versionConflicts.empty(), "环不是缺失也不是版本冲突");

        // 自依赖:最小的环。
        ContentPackageDependencySnapshot self;
        self.packageId = L"com.demo.self";
        self.version = L"1.0.0";
        self.dependencies.push_back(PackageDependency{L"com.demo.self", L"*"});
        const std::vector<AvailablePackage> selfAvailable{MakeAvailable(L"com.demo.self", L"1.0.0")};
        const DependencyResolutionResult selfResult =
            ContentPackageDependencyResolver::Resolve(self, selfAvailable);
        Check(!selfResult.ok, "自依赖不通过");
        Check(selfResult.cycles.size() == 1u && selfResult.cycles[0] == L"com.demo.self -> com.demo.self",
              "自依赖被写成自己指向自己的环");
    }

    // ---- 8. 重复声明被拒 ----
    {
        ContentPackageDependencySnapshot root;
        root.packageId = L"com.demo.app";
        root.version = L"1.0.0";
        root.dependencies.push_back(PackageDependency{L"com.demo.lib", L"^1.0.0"});
        root.dependencies.push_back(PackageDependency{L"com.demo.lib", L"^2.0.0"});

        const std::vector<AvailablePackage> available{
            MakeAvailable(L"com.demo.lib", L"1.0.0"),
            MakeAvailable(L"com.demo.lib", L"2.0.0"),
        };
        const DependencyResolutionResult result =
            ContentPackageDependencyResolver::Resolve(root, available);
        Check(!result.ok, "同一条依赖声明两次不通过");
        Check(result.versionConflicts.size() == 1u, "重复声明报一条");
        if (result.versionConflicts.size() == 1u) {
            Check(Contains(result.versionConflicts[0], L"两次"), "诊断里写明声明了两次");
            Check(Contains(result.versionConflicts[0], L"^1.0.0") &&
                      Contains(result.versionConflicts[0], L"^2.0.0"),
                  "诊断里两个范围都在(作者才看得出取了哪个)");
        }
        // 两份都能满足也不放行:取交集是本轮不该偷偷做的决定。
        Check(result.resolvedOrder.empty(), "重复声明时不给出拓扑序");

        // 没写 id 的依赖也是坏声明。
        ContentPackageDependencySnapshot nameless;
        nameless.packageId = L"com.demo.app";
        nameless.version = L"1.0.0";
        nameless.dependencies.push_back(PackageDependency{L"", L"*"});
        Check(!ContentPackageDependencyResolver::Resolve(nameless, available).ok, "空 id 的依赖被拒");

        // 根包没有快照:解析器不回查磁盘,拿不到声明就该明说,而不是当成"没有依赖"。
        Check(!ContentPackageDependencyResolver::ResolveSnapshotSet(
                   std::vector<ContentPackageDependencySnapshot>{root}, L"com.demo.missingroot", available)
                   .ok,
              "根包没有快照被拒");
        ContentPackageDependencySnapshot blankRoot;
        Check(!ContentPackageDependencyResolver::Resolve(blankRoot, available).ok,
              "根包 id 为空被拒");
    }

    // ---- 9. 快照摘要:同输入同摘要,任一字段变化都会变 ----
    {
        ContentPackageDependencySnapshot base;
        base.packageId = L"com.demo.app";
        base.version = L"1.0.0";
        base.digest = L"sha256:aaaa";
        base.dependencies.push_back(PackageDependency{L"com.demo.lib", L"^1.0.0"});

        const std::wstring digest = DependencySnapshotDigest(base);
        Check(digest.size() == 16u, "摘要是 16 位十六进制");
        Check(digest == DependencySnapshotDigest(base), "同输入同摘要(否则它拿来做变更检测就没有意义)");

        ContentPackageDependencySnapshot other = base;
        other.digest = L"sha256:bbbb";
        Check(DependencySnapshotDigest(other) != digest, "内容摘要变了,快照摘要跟着变");

        other = base;
        other.version = L"1.0.1";
        Check(DependencySnapshotDigest(other) != digest, "包版本变了,快照摘要跟着变");

        other = base;
        other.dependencies.push_back(PackageDependency{L"com.demo.other", L"*"});
        Check(DependencySnapshotDigest(other) != digest, "多一条依赖,快照摘要跟着变");

        other = base;
        other.dependencies[0].versionRange = L"^1.2.0";
        Check(DependencySnapshotDigest(other) != digest, "范围放宽了,快照摘要跟着变");

        // 集合摘要与顺序无关:同一组包交进来的顺序不同,不该是两个身份。
        ContentPackageDependencySnapshot second;
        second.packageId = L"com.demo.lib";
        second.version = L"1.2.0";
        const std::wstring setForward = DependencySnapshotDigest(
            std::vector<ContentPackageDependencySnapshot>{base, second});
        const std::wstring setBackward = DependencySnapshotDigest(
            std::vector<ContentPackageDependencySnapshot>{second, base});
        Check(setForward == setBackward, "集合摘要与输入顺序无关");
    }

    // ---- 10. 快照变了,解析结果跟着变(解析器不缓存、不回查磁盘) ----
    {
        const std::vector<AvailablePackage> available{
            MakeAvailable(L"com.demo.lib", L"1.0.0"),
            MakeAvailable(L"com.demo.lib", L"2.0.0"),
        };

        ContentPackageDependencySnapshot narrow;
        narrow.packageId = L"com.demo.app";
        narrow.version = L"1.0.0";
        narrow.dependencies.push_back(PackageDependency{L"com.demo.lib", L"^1.0.0"});

        ContentPackageDependencySnapshot wide = narrow;
        wide.version = L"1.1.0";
        wide.dependencies[0].versionRange = L"^2.0.0";

        const DependencyResolutionResult narrowResult =
            ContentPackageDependencyResolver::Resolve(narrow, available);
        const DependencyResolutionResult wideResult =
            ContentPackageDependencyResolver::Resolve(wide, available);
        Check(narrowResult.ok && wideResult.ok, "两份快照各自都能满足");
        Check(DependencySnapshotDigest(narrow) != DependencySnapshotDigest(wide),
              "两份快照的身份不同");

        ContentPackageDependencySnapshot broken = narrow;
        broken.dependencies[0].versionRange = L"^3.0.0";
        Check(!ContentPackageDependencyResolver::Resolve(broken, available).ok,
              "快照改坏之后同一次解析立刻判红");
        // 再解一次原来那份:结论必须回到绿 —— 解析没有把上一次的红记在身上。
        Check(ContentPackageDependencyResolver::Resolve(narrow, available).ok,
              "换回合法快照又判绿(解析无跨调用状态)");
    }

    if (g_failures != 0) {
        std::printf("\n失败 %d / %d\n", g_failures, g_checks);
        return 1;
    }
    std::printf("\n跨包依赖快照与解析:全部 %d 项检查通过\n", g_checks);
    return 0;
}
