#!/usr/bin/env bash
# 在 macOS 上真正编译并运行那些只依赖 content/ 纯逻辑层的测试目标。
#
# 为什么需要它:CMake 里这些目标链接 WhaleDesKCore,而 WhaleDesKCore 需要 Windows。
# 先前我在本机只做过 -fsyntax-only,于是"编译通过"被当成了"测试通过";而 CI 里
# 这些步骤其实一直是被跳过的。两者叠加,让这批测试从未真正验证过行为。
#
# 做法:挑出 content/ 下不依赖 Windows 头的源文件,连同测试一起链接。少数还需要
# windows.h 的目标用 scripts/windows-shim(一个最小替身)补齐。
#
# 这不是 CI 的替代品,Windows 专属路径仍然只有 CI 能覆盖。
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/.." && pwd)
cd "$ROOT/src" || exit 2

CXX=${CXX:-clang++}
STD="-std=c++2b -Iinclude -Wno-deprecated-declarations"
SHIM="$HERE/windows-shim"

# 只保留不依赖 Windows 头的实现,否则单个文件就能让整个链接失败。
SRCS=()
for f in $(find content -name '*.cpp' | sort); do
  if $CXX $STD -fsyntax-only "$f" 2>/dev/null; then SRCS+=("$f"); fi
done

# ⚠ **跑这个脚本的时候不要编辑它。** bash 是按需读脚本的:跑到一半改文件,
#    它会从新的字节偏移继续读,于是报出一句和真实问题无关的语法错误
#    (`line N: \`eMaterialPolicy SceneSerializer...' do')。本次会话踩过一次:
#    90 个目标已经全部 PASS,末尾却出现这句,而 `bash -n` 单独跑完全通过。
#    想改脚本,等它跑完。
#
# **别再往下面这份清单里加 content/ 下的 .cpp。**
#
# 上面第 21 行 `find content -name '*.cpp'` 已经自动发现了 content/ 下每一个能
# 独立通过 -fsyntax-only 的实现源。在这里再手写一份,同一个 .o 就会在每个目标的
# 链接清单里出现两次 → `duplicate symbol` → **全部目标 BUILD FAIL**。
#
# 这个坑这次会话里踩过两次:第一次 SearchDedupPolicy.cpp,第二次
# WhaleLibraryRestoreMerge.cpp。两次都是"该自动发现的被我手写登记了"。
# 知道规则和记住规则是两件事,所以把规则写在会被读到的地方 —— 也就是这里。
#
# content/ 之外还有两类刻意写成纯逻辑的实现:创作工作流状态机
# (desktop/control/CreationWorkflow.cpp,CCA-02)和创作工作区策略
# (desktop/control/CreatorWorkspacePolicy.cpp,CCA-04)。它们都不 include 任何
# Windows 头,所以同样能在本机真实编译并运行 —— 否则这些断言会只剩一句
# "Windows 真机待验",而它们恰好是最该每轮都跑的那批:取消 epoch、迟到消息、
# 幂等、预算,以及"拒绝跨作品、越界路径、reparse point、代码产物"。
# 判断标准和上面一致:能过 -fsyntax-only(不加替身头)才算纯逻辑。
# TodayTaskContentProvider.cpp **不在**这一列,尽管它是纯逻辑:它调 TodayTaskStore::Load,
# 而那个实现 import Windows 头(配置持久化要 UTF-16 wchar_t)。所以提供方整体只能在
# Windows 上链接。可测的那一半已经拆到 TodayTaskPresentation(TaskOverflowText 与卡片模型),
# 那一半在本机真跑 —— 见 TodayTaskPresentationTest。
# desktop/widgets/TodayTaskPresentation.cpp 也在这一列(D-2):原生待办卡片的行模型是
# 纯逻辑,而要修的那个 bug —— 卡片画三条写死的待办、从不读存储 —— 恰好只可能在本机
# 验证。少了它,这一条只能等 Windows 真机,而它没有理由等。
for f in desktop/control/CreationWorkflow.cpp \
         desktop/control/CreatorWorkspacePolicy.cpp \
         desktop/control/CreatorPackageTransaction.cpp \
         desktop/control/CreatorToolRegistry.cpp \
         desktop/control/CreatorRuntimeScheduler.cpp \
         desktop/control/CreationRepairPlanner.cpp \
         desktop/control/CreatorReplyInterpreter.cpp \
         desktop/control/ContentApplyRecovery.cpp \
         desktop/control/CreationDraftStore.cpp \
         desktop/control/CreatorToolWorker.cpp \
         desktop/control/CreatorWorkspaceState.cpp \
         desktop/control/WhaleCreatorPathScope.cpp \
         desktop/widgets/TodayTaskPresentation.cpp \
         desktop/widgets/WidgetDataActionContract.cpp \
         desktop/widgets/WeatherProviderSnapshot.cpp \
         desktop/widgets/UiRegionState.cpp \
         desktop/widgets/WhaleWidgetGeometry.cpp \
         desktop/widgets/WidgetRefreshPolicy.cpp \
         desktop/widgets/WidgetIdentityRules.cpp \
         desktop/widgets/NativeWidgetPreset.cpp \
         desktop/widgets/WhaleWidgetRowAdmission.cpp \
         ai/agent/WhaleAgentConfigAuthority.cpp \
         ai/agent/WhaleAiFailureClassifier.cpp \
         ai/pi/WhaleTurnLifecycle.cpp \
         ai/agent/WhaleSessionMigration.cpp \
         ai/agent/WhaleLockOwnership.cpp \
         ai/agent/WhaleLockRecord.cpp \
         desktop/wallpaper/legacy/WhaleWallpaperCyclePolicy.cpp \
         desktop/wallpaper/WhaleApplyRestorePlan.cpp \
         search/SearchTextScoring.cpp \
         search/SearchDedupPolicy.cpp \
         search/WhaleSearchGeneration.cpp \
         search/WhaleFileSearchNotice.cpp \
         search/WhaleGozRecovery.cpp \
         search/WhaleSearchHandoff.cpp \
         ai/pi/WhaleTurnReplyScope.cpp \
         ai/agent/WhaleIniReadLimit.cpp \
         ui/ai/WhaleProfileSwitchGuard.cpp \
         desktop/shell/WhaleDesKtopBandOrder.cpp; do
  if $CXX $STD -fsyntax-only "$f" 2>/dev/null; then
    SRCS+=("$f")
    echo "额外的纯逻辑实现:$f"
  else
    echo "⚠ $f 现在依赖 Windows 头,已从本机链接集合里排除" >&2
  fi
done
echo "可链接的实现源文件:${#SRCS[@]} 个"

# 源码必须用绝对路径喂给编译器:CMake 就是这么做的,于是 __FILE__ 是绝对路径;
# BuiltinWallpaperPackages.cpp 靠 __FILE__ 向上找 assets/wallpapers(不用 cwd ——
# verify-path-layout-contract.ps1 禁止源码依赖当前工作目录)。传相对路径会让
# __FILE__ 变成相对路径,那个查找就失败。
# 测试用 wmain 作入口(Windows 控制台程序),macOS 上需要一个 main 转接。
cat >/tmp/wmain_shim.cpp <<'SHIM'
extern int wmain();
int main() { return wmain(); }
SHIM

PASS=0; FAIL=0; SKIP=0

run() {  # run <目标名> <测试源文件名> <额外源文件...>
  local name="$1" file="$2"; shift 2
  printf '%-26s ' "$name"
  if ! $CXX $STD -I"$SHIM" -O1 -o "/tmp/run_$name" /tmp/wmain_shim.cpp \
       "$ROOT/src/tests/$file" "$@" "${SRCS[@]}" 2>/tmp/build_"$name"; then
    echo "BUILD FAIL"
    grep -E "error:" /tmp/build_"$name" | head -4 | sed 's/^/      /'
    FAIL=$((FAIL+1)); return
  fi
  local out rc=0
  out=$("/tmp/run_$name" 2>&1) || rc=$?
  if [ "$rc" -eq 0 ]; then
    echo "PASS"
    printf '%s\n' "$out" | grep -E "ALL CHECKS|PASSED|FAIL|failure" | tail -3 | sed 's/^/      /'
    PASS=$((PASS+1))
  else
    echo "RUN FAIL (rc=$rc)"
    printf '%s\n' "$out" | tail -12 | sed 's/^/      /'
    FAIL=$((FAIL+1))
  fi
}

echo
echo "--- 纯逻辑(content/ 子集,无 Windows 依赖)---"
# SpriteMaterialPolicy 是唯一能同时钉住两个渲染后端的地方:D3D11 那份本机编译不了，
# 但'什么形态能画、什么形态该被拒'是纯逻辑，于是后端口径的一致性能每轮都验。
# WebAudioEnvelope 是 host->page 音频信封:它把 content/ 的 AudioSpectrumFrame 变成
# shim 会接受的 JSON。整条链没有一行 Windows 代码,所以能在本机跑;
# 另一半(页面侧 shim)由 tests/WebAudioEnvelopeParity.mjs 一起对。
for t in CreationWorkflowStateTest ContentCandidateDigestTest CreatorWorkspacePolicyTest ContentCandidateLedgerTest CreatorPackageTransactionTest CreatorToolRegistryTest CreatorToolWorkerTest CreatorRuntimeSchedulerTest CreationRepairPlannerTest RenderEvidenceTest RenderEvidenceSampleBindingTest CapabilityCatalogTest CreatorReplyInterpreterTest ContentApplyRecoveryTest CreationDraftStoreTest VisualReviewGateTest ContentReleaseGateTest ContentPackageValidatorTest JsonStringFieldTest ContentCandidateReceiptTest WebAudioEnvelope InputBusPublisher AudioIngress BindingResponse WhaleSceneRuntimeTest SceneSpatial3D InputBusCore PointerAttribution SpriteTextureContract SceneTextureFixture BuiltinWallpaperPackages SpriteMaterialPolicy SceneSerializerSelfTest ContentSelfTests TodayTaskPresentationTest WidgetDataActionContractTest ShippedPackagesValidate SearchRankingBaselineTest ExamplePackagesLoad WhaleSceneTimelinePolicyTest WhaleSceneBehaviorPolicyTest ShippedAnimationContinuity WidgetGeometryTest ShippedWidgetGeometry WidgetRefreshPolicyTest ShippedPackageAssets AgentConfigAuthorityTest TurnLifecycleTest SessionMigrationTest LockOwnershipTest LockRecordTest LibraryRowFilterTest WallpaperCyclePolicyTest SearchDedupPolicyTest SearchGenerationTest FileSearchNoticeTest GozRecoveryTest SearchHandoffTest TurnReplyScopeTest DesktopBandOrderTest LibraryRestoreMergeTest WidgetRowAdmissionTest IniReadLimitTest CreatorPathScopeTest ProfileSwitchGuardTest SearchIsolationPolicyTest SceneBackendGapTest ScenePrimitivePolicyTest AiFailureClassifierTest ApplyRestorePlanTest ConversationCompactionTest AttachmentPolicyTest ContentPackageDependencyTest WebSourcePolicyTest; do
  run "$t" "$t.cpp"
done

echo
echo "--- 只能在 Windows 上验证的目标 ---"
echo "  MediaWallpaperPackageTest       跳过(CI-only)"
echo "  ContentWebReplacementContinuity 跳过(CI-only)"
echo "  ContentSkillLoading             跳过(CI-only)"
echo "      共同原因:三者都 include WallpaperLibrary.h 或 NativeTools.h,而那两条链都会"
echo "      拉到 UnicodeProfileFile.h:72 的 static_assert(sizeof(wchar_t) == 2)"
echo "      (Windows 配置持久化要求 UTF-16 wchar_t)。macOS 的 wchar_t 是 4 字节,"
echo "      这是产品自身的设计约束,不是替身的缺陷 —— 绕过它去换取离线验证,正是 shim"
echo "      头部写着的'替身缺陷伪装成产品缺陷'。这三个目标只有 CI 能覆盖。"
echo "  SceneD2DRendererTest           跳过(CI-only)"
echo "  SceneD3D11Test                 跳过(CI-only)"
echo "  SceneD3D11TexturedSpriteTest   跳过(CI-only)"
echo "  WallpaperAudioTapTest          跳过(CI-only)"
echo "      它和上面几条的理由都不同,值得单独说:它要一台有回放端点的机器。CI 虚机通常"
echo "      没有,于是它走的是『没有默认播放设备』那一支 —— 那一支同样是真断言(原因文本"
echo "      必须留、宿主才能写进 DiagnosticsText;线程必须仍在退避重试;3 秒墙钟里 CPU"
echo "      不能烧掉 1 秒)。但『静音读作静音』只有当机器真有端点时才覆盖得到。所以它"
echo "      属于 Windows 而不属于替身:伪造一个 loopback 端点等于伪造被测对象。"
echo "      这两个的理由**不一样**,分开写:"
echo "        SceneD2DRendererTest  真要 D2D1 设备 + WIC 位图回读,换不了替身。"
echo "        SceneD3D11Test        四个自测里三个已经搬进 ContentSelfTests 了 —— 见"
echo "                             WhaleD3D11RenderPolicy.cpp。剩下两个挪不动,理由不同:"
echo "                             粒子那条的**头文件**就 include 了 d3d11.h(依赖在声明里,"
echo "                             不在归档位置);TransformMath 是 Windows-only .cpp 里的"
echo "                             文件局部符号,没有别的入口。SceneD3D11TexturedSpriteTest 更进一步:它要真实的"
echo "                              D3D11 设备、交换链、WIC 写 PNG 与像素回读,一样都替不了。"
echo "      这一条我第一版写成了'要真实 D3D11 设备',是**错的**:那只对 D2D 那条成立。"
echo "      写错理由比不写更麻烦 —— 它会让人以为这里需要一个 GPU,"
echo "      而真正的改进方向是把那几个纯逻辑自测搬到不含 d3d11.h 的文件里去。"
SKIP=$((SKIP+7))  # 上一节列出的 Windows-only 目标

[ "$FAIL" -eq 0 ]
