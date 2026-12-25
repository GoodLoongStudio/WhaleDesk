import fs from "node:fs";
import assert from "node:assert/strict";

const read = (path) => fs.readFileSync(path, "utf8");

const header = read("src/include/whaledesk/ConversationPanel.h");
const panel = read("src/ui/ai/ConversationPanel.cpp");
const panelImpl = read("src/ui/ai/ConversationPanelImpl.inc");
const creator = read("src/ui/ai/ContentCreatorDialog.cpp");
const creatorHeader = read("src/include/whaledesk/ContentCreatorDialog.h");
const search = read("src/ui/search/SearchWindow.cpp").replace(/\r\n/g, "\n");
const searchHeader = read("src/include/whaledesk/SearchWindow.h");
const bridge = read("src/desktop/control/ContentCreatorBridge.cpp").replace(/\r\n/g, "\n");
const skillBrowser = read("src/ui/wallpaper/ContentSkillBrowserDialog.cpp");
const library = read("src/ui/wallpaper/WallpaperLibraryWindowV2.cpp");
const wallpaperSkill = read("skills/wallpaper-content/SKILL.md");
const widgetSkill = read("skills/widget-content/SKILL.md");

assert.ok(header.includes("PiRuntime& SharedConversationPiRuntime() noexcept"));
assert.match(panel, /PiRuntime& SharedConversationPiRuntime\(\) noexcept[\s\S]*return gPiRuntime/);

assert.match(creatorHeader, /ShowContentCreatorDialog/);
assert.match(creator, /WhaleDesK.Native.ContentCreatorDialog/);
assert.match(creator, /AI 创作/);
assert.match(creator, /skill_share::CreatorShareCardText\(\)/);
assert.match(creator, /skill_share::ExternalAgentPrompt\(\)/);
assert.match(creator, /content-review/);
assert.match(bridge, /content-package-basics/);
assert.match(bridge, /wallpaper-content/);
assert.match(bridge, /widget-content/);
assert.match(bridge, /content-review/);
assert.ok(skillBrowser.includes('ExecuteNativeToolRaw(') && skillBrowser.includes('"content_skill_get"'));
assert.ok(creator.includes("SharedConversationPiRuntime()"));
assert.match(creator, /HWND FindOpenCreatorWindow\(ContentCreatorKind(?: \/\*kind\*\/| kind)\)/,
  "reopening the same creator kind must activate the existing surface instead of stacking hidden windows");
assert.match(creator, /void ActivateCreatorWindow\(HWND hwnd\)[\s\S]*SetWindowPos\(hwnd, HWND_TOP[\s\S]*BringWindowToTop\(hwnd\)[\s\S]*SetForegroundWindow\(hwnd\)/,
  "a creator opened from another foreground process must be explicitly surfaced");
assert.match(creator, /if \(HWND existing = FindOpenCreatorWindow\(kind\)\)[\s\S]*ActivateCreatorWindow\(existing\);[\s\S]*return true;/,
  "clicking AI create again must bring the existing creator to the front");
assert.match(creator, /WS_EX_APPWINDOW, kCreatorWindowClass, title,[\s\S]*placement\.x, placement\.y, placement\.width, placement\.height,[\s\S]*nullptr, nullptr, instance, state/,
  "the modeless creator must be an independent top-level window, not owned by the hidden SearchWindow");
assert.match(bridge, /AllowSetForegroundWindow\(targetProcessId\)/,
  "the foreground Wallpaper Library must grant the running WhaleDesK process permission to activate the creator");
assert.ok(creator.includes("pi->AskAsync("));
assert.ok(creator.includes("InstallContentPackage("));
assert.ok(creator.includes("CreateContentWidget("));
assert.ok(creator.includes("ApplyLibraryItem("));
assert.ok(creator.includes("WhaleContentPackage::Load("));
assert.match(creator, /FindGeneratedPackagePath/);
assert.ok(creator.includes("EnableWindow(preview, TRUE)"));
// The library button is no longer simply enabled when a package loads: a validated
// package is installed to the library automatically, so the button has to go dead once
// that has happened. Leaving it live would invite a click that does nothing.
assert.match(creator, /EnableWindow\(library, installedToLibrary \? FALSE : TRUE\);/,
  "the library button must be disabled once the package is already in the library");
// Applying a widget mints a NEW instance (WidgetService::CreateContent takes no
// duplicate guard), so Apply must not stay live against an already-applied
// candidate -- a second click would add a duplicate widget.
assert.match(creator, /void UpdateApplyAvailability\(\) \{[\s\S]*?EnableWindow\(apply,[\s\S]*?generatedPackage != appliedPackageRoot/,
  "apply must be gated on the package not already having been applied this session");
assert.match(creator, /UpdateApplyAvailability\(\);/,
  "loading a valid package must route apply through the availability guard");
assert.match(creator, /appliedPackageRoot = generatedPackage;\s*\n\s*UpdateApplyAvailability\(\);/,
  "a successful apply must mark the package applied and disable apply");
assert.doesNotMatch(creator, /EnableWindow\(apply, TRUE\)/,
  "apply must never be enabled unconditionally");
assert.match(creator, /previewPane/);
assert.match(creator, /LoadPreviewBitmap/);
assert.match(creator, /WhaleSceneD2DRenderer/);
assert.match(creator, /StartLivePreview/);
assert.match(creator, /DrawLivePreview/);
assert.match(creator, /kPreviewTimerId/);
assert.match(creator, /PreviewSandboxState/);
assert.match(creator, /TogglePreviewPlayback/);
assert.match(creator, /ReloadPreview/);
assert.match(creator, /SetFullscreenPreview/);
assert.match(creator, /VK_ESCAPE/);
assert.match(creator, /VK_SPACE/);
assert.ok(creator.includes('button(L"暂停"') || creator.includes('SetWindowTextW(previewPlayPause, previewPlaying ? L"暂停" : L"播放")'));
assert.match(creator, /FindGeneratedPackageDirectoryCandidate/);
assert.match(creator, /已自动补齐内容包扩展名/);
assert.match(creator, /DrawPrimaryAction/);
assert.match(creator, /CreatorPreset/);
assert.match(creator, /天气组件/);
assert.match(creator, /治愈猫咪/);
assert.match(creator, /Regenerate\(\)/);

// The surface must be cancellable. It used to have no stop at all: SetBusy
// disabled the send button and relabelled it "生成中…", leaving 新对话 and
// closing as the only exits -- both of which reach the shared Pi runtime and
// stop the *conversation* panel's turn too. The send button now doubles as the
// stop button, matching the conversation surface, and stays enabled while busy.
assert.match(creator, /EnableWindow\(send, TRUE\);/,
  "the send button must stay enabled while a turn runs, or there is no way to cancel");
assert.doesNotMatch(creator, /L"生成中…"/,
  "the send button must not relabel itself into a dead disabled control");
assert.doesNotMatch(creator, /EnableWindow\(send, !value\);/,
  "send must not be disabled by SetBusy");
assert.match(creator, /void StopGenerating\(\)[\s\S]*?pi->Stop\(\)/,
  "stopping must actually reach the Pi runtime");
assert.match(creator, /bool stopRequested\{\}/,
  "the stop must be recorded so the done handler can report it");
assert.match(creator, /if \(id == kSendId && HIWORD\(wParam\) == BN_CLICKED\) \{\s*\n\s*if \(state->busy\) state->StopGenerating\(\);/,
  "clicking send while busy must cancel rather than submit");
assert.match(creator, /state->stopRequested = false;[\s\S]*?SetWindowTextW\(state->resultNote/,
  "a cancelled turn must be reported as cancelled, not as 请求结束");
assert.match(creator, /generatedPackageIsCurrentRound = false;\s*\n\s*stopRequested = false;/,
  "starting a new turn must clear the stop flag");

// A refused request must never be reported as a completed generation.
// The creator and the conversation panel share one PiRuntime but each keeps its
// own busy latch, so while the panel is mid-turn the creator's latch is clear,
// SendPrompt reaches AskAsync, and the runtime's refusal arrives here as an
// ordinary done string. This pins both the handling and the string coupling --
// if either side renames the message, the match below fails rather than the user
// quietly being told an unsent request "已完成".
assert.match(creator, /kBusyRejectionMarker\[\] = L"Pi Runtime 正忙"/,
  "the busy-rejection marker must be declared");
assert.match(creator, /if \(done && done->find\(kBusyRejectionMarker\) != std::wstring::npos\)/,
  "a refused request must be detected in kRequestDone");
assert.match(creator, /未发送，当前有任务在进行/,
  "a refused request must say it was not sent");

// The refusal string used to be written inline in PiRuntime.cpp as
// onDone(L"Pi Runtime 正忙"). The AI-03 fix moved the wording into the turn-phase
// verdict so Running and Stopping can say different things, which broke the old
// grep below while the three sides were still coupled only by a human promise.
// So pin the coupling itself: one prefix constant, referenced by the creator's
// marker and by the verdict text.
const lifecycle = read("src/include/whaledesk/WhaleTurnLifecycle.h");
assert.match(lifecycle, /inline constexpr wchar_t kTurnRejectionPrefix\[\] = L"Pi Runtime 正忙"/,
  "the shared rejection prefix must exist with the creator's marker value");
const rejectionPrefix = [...lifecycle.matchAll(/kTurnRejectionPrefix\[\] = L"([^"]*)"/g)][0][1];
assert.match(creator, new RegExp(`kBusyRejectionMarker\\[\\] = L"${rejectionPrefix.replace(/[.*+?^${}()|[\]\\]/g, "\\$&")}"`),
  "the creator's busy-rejection marker must equal the shared prefix");
const runtime = read("src/ai/pi/PiRuntime.cpp");
const emitted = [...runtime.matchAll(/onDone\(L"([^"]*)"\)/g)].map((m) => m[1]);
assert.match(runtime, /if \(onDone\) onDone\(verdict\.reason\)/,
  "PiRuntime must still emit the refusal through onDone (from the phase verdict)");
assert.match(runtime, /compare_exchange_strong/,
  "the refusal must come from an atomic phase transition, not a read-then-write race");
assert.ok(emitted.every((text) => text !== "本轮生成已完成"),
  "PiRuntime must not emit the creator's completion wording");

// A failed regenerate must not read as "apply the old generation anyway".
// SetGeneratedPackage returns early on a validation failure without clearing
// generatedPackage, so the previous candidate stays loaded with live Apply
// buttons. The result note has to say which round the visible package came from.
assert.match(creator, /bool generatedPackageIsCurrentRound\{\}/,
  "creator must track whether the loaded package came from the current round");
assert.match(creator, /generatedPackageIsCurrentRound = false;[\s\S]*?agent->ReloadConfig\(\)/,
  "a new round must clear the current-round marker before it runs");
assert.match(creator, /generatedPackage = path;\s*\n(?:\s*[^\n]+\n){0,4}\s*generatedPackageIsCurrentRound = true;/,
  "resolving a package must mark it as belonging to the current round");
assert.match(creator, /!state->generatedPackageIsCurrentRound[\s\S]*?上一版候选，应用会使用它/,
  "a finished round that produced no package must disclose that the visible candidate is the previous one");

assert.ok(search.includes("creator::ShowContentCreatorDialog(instance_, hwnd_, l3_, kind)"));
assert.match(searchHeader, /bool OpenContentCreator\(creator::ContentCreatorKind kind\)/,
  "deferred creator opening must retain a real success/failure result inside the host");
assert.match(search, /case kDeferredOpenCreatorMessage:[\s\S]*OpenContentCreator\(kind\)/,
  "actual creator construction must happen later in the host message loop");
// T04:搜索窗挂带后是 Explorer 带父窗口的子窗口,FindWindowW 枚举不到 ——
// 创作 IPC 的跨进程入口已整体搬到 HelperProc。把检查范围收缩到 helper 函数体,
// 而不是继续在 hwnd_ 的 switch 里找那个已经迁走的 case。
const helperAt = search.indexOf("LRESULT CALLBACK SearchWindow::HelperProc");
assert.notStrictEqual(helperAt, -1,
  "T04: the helper window must own the cross-process IPC entry point");
const helperTail = search.slice(helperAt);
const helperEnd = helperTail.search(
  /\n(?:LRESULT CALLBACK|void SearchWindow::|WNDCLASSEXW|bool SearchWindow::)/);
assert.ok(helperEnd > 0, "helper procedure must have a verifiable boundary");
const helperProc = helperTail.slice(0, helperEnd);
// helper 用 if 链(wParam/lParam 直接可读),hwnd_ 用 switch —— 两种写法都认,
// 但"必须异步排队 + 立即 ACK"与"绝不同步构造"两条强度一点不放松。
assert.match(helperProc,
  /(?:case WM_COPYDATA:|if \(message == WM_COPYDATA\))[\s\S]*PostMessageW\([\s\S]*kDeferredOpenCreatorMessage[\s\S]*return TRUE;/,
  "legacy WM_COPYDATA must queue creator construction and ACK immediately");
assert.doesNotMatch(helperProc, /OpenContentCreator\(|ShowContentCreatorDialog\(/,
  "cross-process WM_COPYDATA must never synchronously construct the creator window");
assert.match(bridge, /const HWND running = FindWindowW\(search_band::kSearchBandHelperClass, nullptr\);[\s\S]*if \(running\) \{[\s\S]*if \(SendToRunningApp\(kind\)\) return true;[\s\S]*return false;/,
  "when the running host rejects creator creation, the library must show failure instead of ShellExecute false-success");
assert.match(bridge, /kSearchBandHelperClass/,
  "the bridge must reach the helper top-level window, the only cross-process contact point");
assert.doesNotMatch(bridge, /FindWindowW\(kSearchWindowClass/,
  "a band child window cannot be found by FindWindowW; the old class name must not return");
assert.doesNotMatch(search, /OpenContentCreator[sS]{0,800}ShowConversationPanel/);

// T05:另外三处跨进程通知也不能再找带子窗口 —— helper 是唯一接触点;
// 三类消息(注册消息 / WM_COMMAND 102 / 预览 COPYDATA)都在 HelperProc 集中转发。
const apiNotifications = read("src/include/whaledesk/ApiProfileNotifications.h").replace(/\r\n/g, "\n");
const nativeTools = read("src/ai/tools/NativeTools.cpp").replace(/\r\n/g, "\n");
const generatedPreview = read("src/desktop/preview/GeneratedDesktopPreview.cpp").replace(/\r\n/g, "\n");
for (const [name, text] of [
  ["ApiProfileNotifications.h", apiNotifications],
  ["NativeTools.cpp", nativeTools],
  ["GeneratedDesktopPreview.cpp", generatedPreview],
]) {
  assert.match(text, /FindWindowW\(search_band::kSearchBandHelperClass, nullptr\)/,
    `${name} must find the helper top-level window`);
  assert.doesNotMatch(text, /FindWindowW\(kSearchWindowClass/,
    `${name} must not fall back to a band child window that FindWindowW cannot see`);
}
assert.match(helperProc,
  /api_profile_notifications::ChangedMessage\(\)[\s\S]*PostMessageW\(self->hwnd_, message, wParam, lParam\)/,
  "API profile changes must be relayed through the helper to the search window");
assert.match(helperProc,
  /message == WM_COMMAND && LOWORD\(wParam\) == kNativeSettingsCommandId &&[\s\S]*HIWORD\(wParam\) == BN_CLICKED[\s\S]*PostMessageW\(self->hwnd_, message, wParam, lParam\)/,
  "the settings WM_COMMAND from NativeTools must be relayed through the helper");
assert.match(search, /case WM_COMMAND:[\s\S]*LOWORD\(wParam\) == kNativeSettingsCommandId[\s\S]*OpenSettingsCenter\(\)/,
  "the relayed settings command must have a real handler, not become a no-op");
assert.match(helperProc,
  /data->dwData == preview::kCopyDataTag[\s\S]*std::wstring copied[\s\S]*SendMessageW\(self->hwnd_, WM_COPYDATA[\s\S]*return TRUE;/,
  "preview COPYDATA must copy the payload, forward it on the same thread, and ACK");
assert.match(generatedPreview, /SendMessageTimeoutW\(target, WM_COPYDATA[\s\S]*result != 0/,
  "the preview sender must still require a real receiver ACK");

assert.match(library, /✨ AI 创作/);
assert.ok(library.includes("place(creatorButton, creatorLeft, S(10), creatorW, S(38))"));

for (const skill of ["content-package-basics", "wallpaper-content", "content-review"]) {
  assert.ok(bridge.includes(skill), `wallpaper creator prompt must require ${skill}`);
}
for (const skill of ["content-package-basics", "widget-content", "content-review"]) {
  assert.ok(bridge.includes(skill), `widget creator prompt must require ${skill}`);
}
assert.ok(bridge.includes(".wdwall"), "wallpaper creator must be preview-first .wdwall");
assert.ok(bridge.includes(".wdwidget"), "widget creator must be preview-first .wdwidget");

assert.match(wallpaperSkill, /^name: wallpaper-content$/m);
assert.match(widgetSkill, /^name: widget-content$/m);
assert.match(wallpaperSkill, /.mdwall/);
assert.match(widgetSkill, /.mdwidget/);

console.log("content creator mode contract: PASS");


assert.match(creator, /CreatorConversationPath\(ContentCreatorKind kind\)[\s\S]*conversation\.txt/,
  "creator history must be persisted inside the active creator workspace");
assert.match(creator, /PopulateApiProfiles\(\);\s*InitializeConversation\(\);[\s\S]*?RestoreDraft\(\);[\s\S]*?LoadSkill\(\);/,
  "opening the creator must restore history and draft instead of resetting the session");
assert.match(creator, /try\s*\{\s*RestoreDraft\(\);\s*\}\s*catch/,
  "draft restore must be guarded so a bad draft cannot block opening the creator");
assert.match(creator, /void ResetSession\(\)[\s\S]*StartNewCreatorWorkspace\(kind\)[\s\S]*UseWorkspace\(workspace\)/,
  "New Conversation must create a new durable creator workspace instead of deleting the old transcript");
assert.match(creator, /history = button\(L"历史", kHistoryId\)/,
  "creator UI must expose a history switcher beside New Conversation");
assert.match(creator, /void ShowHistoryMenu\(\)[\s\S]*ListCreatorWorkspaces\(kind\)[\s\S]*UseWorkspace\(visible\[index\]\)/,
  "creator history must switch the active workspace, not merely repaint old text");
assert.match(bridge, /std::wstring StartNewCreatorWorkspace\(ContentCreatorKind kind\)/,
  "creator bridge must mint a new workspace identity for a new conversation");
assert.match(bridge, /bool ActivateCreatorWorkspace\(ContentCreatorKind kind, std::wstring_view workspaceRoot\)/,
  "creator bridge must support returning to an older workspace");
assert.match(bridge, /std::vector<std::wstring> ListCreatorWorkspaces\(ContentCreatorKind kind\)/,
  "creator bridge must enumerate durable historical workspaces");
assert.match(creator, /case WM_CLOSE:[\s\S]*state->SaveTranscript\(\);[\s\S]*DestroyWindow/,
  "closing the creator must save the conversation before destroying the surface");
assert.match(creator, /这是关窗或重启前保存下来的同一段对话/,
  "the first post-restart turn must receive the saved conversation as context");
assert.doesNotMatch(creator, /void AppendTranscript\(std::wstring_view text\)\s*\{\s*AppendTranscript\(/,
  "transcript persistence must never recurse during streaming");

assert.match(panelImpl, /std::wstring conversationId;/,
  "main AI state must own a durable conversation identity");
assert.match(panelImpl, /bool SaveConversationArchive\(const ConversationState& state\)/,
  "main AI must persist visible conversations across process restarts");
assert.match(panelImpl, /void StartNewConversation\(ConversationState& state\)[\s\S]*SaveConversationArchive\(state\)[\s\S]*state\.conversationId = NewConversationId\(\)/,
  "New Conversation must archive the current chat before creating another id");
assert.match(panelImpl, /void ShowConversationHistoryMenu\(ConversationState& state\)[\s\S]*ListConversationArchives\(state\.mode\)[\s\S]*LoadConversationIntoState/,
  "the main AI history control must list and switch archived conversations");
assert.match(panelImpl, /if \(PointIn\(state->historyRect, point\)\) \{\s*ShowConversationHistoryMenu\(\*state\);/,
  "the existing history icon must open conversation history instead of scrolling to the top");
assert.match(panelImpl, /RestoreActiveConversation\(\*state\);/,
  "main AI startup must reopen the active durable conversation");
assert.match(panelImpl, /这是用户切回或重启后恢复的同一段对话/,
  "a restored main-AI chat must feed recent context back to the model");
assert.match(panel, /ActivateConversationModeSession\(state, mode\)/,
  "switching AI modes must restore that mode's active conversation instead of clearing it");
