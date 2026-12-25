import fs from "node:fs";
import assert from "node:assert/strict";

const read = (p) => fs.readFileSync(p, "utf8");
const bridgeHeader = read("src/include/whaledesk/ContentCreatorBridge.h");
const bridge = read("src/desktop/control/ContentCreatorBridge.cpp").replace(/\r\n/g, "\n");
const search = read("src/ui/search/SearchWindow.cpp").replace(/\r\n/g, "\n");
const creator = read("src/ui/ai/ContentCreatorDialog.cpp");

// Cross-process open must ACK/queue only. Creator construction performs API,
// transcript and Skill I/O and must never be inside a 3-second sender timeout.
assert.match(bridgeHeader, /kContentCreatorOpenAck/);
assert.match(bridge, /RegisterWindowMessageW\(\s*L"WhaleDesK\.ContentCreator\.OpenRequest\.v2"\s*\)/);
assert.match(bridge, /SendMessageTimeoutW\([\s\S]*openMessage[\s\S]*kContentCreatorOpenAck/);
assert.match(search, /message == creatorOpenMessage[\s\S]*PostMessageW\([\s\S]*kDeferredOpenCreatorMessage[\s\S]*return creator::kContentCreatorOpenAck;/,
  "v2 IPC must queue creator creation and ACK before doing heavy initialization");

// T04:创作 COPYDATA 分支已从 hwnd_ 的 switch 搬到 HelperProc(带子窗口
// FindWindowW 不可达)。先在 helper 函数体内定位,不要再拿 hwnd_ 里的
// "case WM_DISPLAYCHANGE:" 当边界 —— 那个 WM_COPYDATA 现在只处理 gozd 结果。
const helperAt = search.indexOf("LRESULT CALLBACK SearchWindow::HelperProc");
assert.notStrictEqual(helperAt, -1);
const helperTail = search.slice(helperAt);
const helperEnd = helperTail.search(
  /\n(?:LRESULT CALLBACK|void SearchWindow::|WNDCLASSEXW|bool SearchWindow::)/);
assert.ok(helperEnd > 0);
const helperProc = helperTail.slice(0, helperEnd);
const copyAt = helperProc.search(
  /(?:case WM_COPYDATA:|if \(message == WM_COPYDATA\))/);
assert.notStrictEqual(copyAt, -1);
const copyBlock = helperProc.slice(copyAt);
assert.match(copyBlock, /PostMessageW\([\s\S]*kDeferredOpenCreatorMessage/,
  "legacy WM_COPYDATA must also be converted to deferred creator creation");
assert.doesNotMatch(copyBlock, /OpenContentCreator\(/,
  "cross-process WM_COPYDATA must never synchronously construct the creator");

// The actual work happens later in the normal UI message loop.
assert.match(search, /case kDeferredOpenCreatorMessage:[\s\S]*OpenContentCreator\(kind\)/);

// DialogState has exactly one owner across CreateWindowExW failure.
// WM_CREATE returning -1 causes WM_DESTROY before CreateWindowExW returns.
assert.match(creator, /bool windowOwnsLifetime\{\};/);
assert.match(creator, /auto stateHolder = std::make_unique<DialogState>\(\);[\s\S]*auto\* state = stateHolder\.get\(\);/);
assert.match(creator, /if \(!window\) \{[\s\S]*MakeChatLaunchProfile[\s\S]*return false;\s*\}/,
  "failed creation must restore the shared runtime to Chat profile");
assert.match(creator, /state->windowOwnsLifetime = true;\s*\n\s*stateHolder\.release\(\);/,
  "window ownership must transfer only after CreateWindowExW succeeds");
assert.match(creator, /SetWindowLongPtrW\(hwnd, GWLP_USERDATA, 0\);\s*\n\s*if \(state->windowOwnsLifetime\) delete state;/,
  "WM_DESTROY may delete only state whose lifetime was transferred to the HWND");

const showAt = creator.indexOf("bool ShowContentCreatorDialog(");
const showBody = creator.slice(showAt);
assert.doesNotMatch(showBody, /if \(!window\) \{\s*delete state;/,
  "CreateWindowExW failure must never double-delete DialogState");

// Failed control creation needs an exact diagnostic instead of a generic
// "窗口没有成功创建" symptom.
assert.match(creator, /WM_CREATE 控件初始化失败；缺失=/);
assert.match(creator, /CreateWindowExW 创建 AI 创作窗口失败/);

console.log("creator open stability contract: PASS");


// The sender must distinguish "request queued" from "window really exists".
assert.match(bridgeHeader, /kContentCreatorOpenVisible/);
assert.match(bridgeHeader, /kContentCreatorOpenReady/);
assert.match(bridgeHeader, /UINT OpenStatusMessage\(\) noexcept/);
assert.match(bridge, /WhaleDesK\.ContentCreator\.OpenStatus\.v2/);
assert.match(bridge, /等待窗口真实创建/);
assert.match(bridge, /statusMessage[\s\S]*kContentCreatorOpenReady[\s\S]*kContentCreatorOpenVisible/,
  "a queued request must not be reported successful until the host reports a real window");
assert.match(search, /message == creatorStatusMessage[\s\S]*IsContentCreatorDialogReady\(kind\)[\s\S]*IsContentCreatorDialogOpen\(kind\)/,
  "SearchWindow must expose cheap real-window state to the sender");

// Heavy creator state may fail or stall, but it must never prevent the shell from
// appearing. WM_CREATE creates controls only, then posts the expensive load.
assert.match(creator, /kInitializeCreatorMessage/);
assert.match(creator, /SetWindowTextW\(note, L"正在加载 AI 创作环境…"/);
assert.match(creator, /PostMessageW\(window, kInitializeCreatorMessage/);
assert.match(creator, /case kInitializeCreatorMessage:[\s\S]*InitializeAfterOpen\(\)/);
assert.match(creator, /void InitializeAfterOpen\(\)[\s\S]*PopulateApiProfiles\(\)[\s\S]*InitializeConversation\(\)[\s\S]*LoadSkill\(\)/,
  "API/history/Skill loading must happen only after top-level creator construction");
const createControls = creator.slice(
  creator.indexOf("bool CreateControls()"),
  creator.indexOf("void InitializeAfterOpen()")
);
assert.doesNotMatch(createControls, /PopulateApiProfiles\(\);/);
assert.doesNotMatch(createControls, /InitializeConversation\(\);/);
// fa2844b6 converted LoadSkill() from disk/tool I/O into a pure in-memory share card,
// so calling it during CreateControls() is cheap as long as it never performs I/O.
const loadSkillAt = creator.indexOf("void LoadSkill() const");
assert.notStrictEqual(loadSkillAt, -1, "LoadSkill() must remain defined");
const copySkillAt = creator.indexOf("void CopySkillToClipboard(", loadSkillAt);
assert.ok(copySkillAt > loadSkillAt, "LoadSkill() must precede CopySkillToClipboard()");
const loadSkillBody = creator.slice(loadSkillAt, copySkillAt);
assert.match(loadSkillBody, /skill_share::CreatorShareCardText\(\)/,
  "LoadSkill() in CreateControls() must stay backed by the in-memory share card");
assert.doesNotMatch(loadSkillBody, /ExecuteNativeTool|content_skill_get|std::ifstream|CreateProcessW/,
  "LoadSkill() must not perform disk, tool, or process I/O while CreateControls() calls it");
