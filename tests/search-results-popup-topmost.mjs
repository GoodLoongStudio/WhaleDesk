import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const repoRoot = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const read = (rel) => fs.readFileSync(path.join(repoRoot, rel), "utf8").replace(/\r\n/g, "\n");

const header = read("src/include/whaledesk/SearchWindow.h");
const cpp = read("src/ui/search/SearchWindow.cpp");

// 1. Declarations in SearchWindow.h
assert.match(header, /struct ResultsPopupState\b/, "SearchWindow.h must declare ResultsPopupState RAII wrapper");
assert.match(header, /void UpdateResultsPopup\(\);/, "SearchWindow.h must declare UpdateResultsPopup");
assert.match(header, /void HideResultsPopup\(\);/, "SearchWindow.h must declare HideResultsPopup");
assert.match(header, /static LRESULT CALLBACK ResultsPopupProc\(/, "SearchWindow.h must declare ResultsPopupProc");

// 2. Popup class and non-activating topmost layered styles
assert.match(cpp, /WhaleDesK\.Native\.SearchResultsPopup/, "Popup window class must use WhaleDesK.Native.SearchResultsPopup");
assert.match(
  cpp,
  /WS_EX_TOPMOST\s*\|\s*WS_EX_TOOLWINDOW\s*\|\s*WS_EX_NOACTIVATE\s*\|\s*WS_EX_LAYERED/,
  "Popup must be created as non-activating topmost layered toolwindow",
);

// 3. IME-safe Z-order: only promote to HWND_TOPMOST on hidden->visible transitions
const updateStart = cpp.indexOf("void SearchWindow::UpdateResultsPopup()");
assert.ok(updateStart > 0, "Expected UpdateResultsPopup definition");
const updateBody = cpp.slice(updateStart, cpp.indexOf("LRESULT CALLBACK SearchWindow::ResultsPopupProc", updateStart));
assert.match(updateBody, /const bool wasVisible = resultsPopup_\.visible;/, "UpdateResultsPopup must snapshot prior visibility");
assert.match(updateBody, /wasVisible\s*\?\s*\(SWP_NOZORDER\s*\|\s*SWP_NOACTIVATE\s*\|\s*SWP_SHOWWINDOW\)/, "Visible popup updates must preserve Z-order so IME candidate bar stays above");
assert.match(updateBody, /wasVisible\s*\?\s*nullptr\s*:\s*HWND_TOPMOST/, "Popup must raise to HWND_TOPMOST only on hidden->visible transition");
assert.match(updateBody, /GUID_WICPixelFormat32bppPBGRA/, "Shell icons must convert to premultiplied BGRA for layered D2D popup");

// 4. Band-mode capsule stays collapsed; fallback temporarily lifts when expanded
const setExpandedStart = cpp.indexOf("void SearchWindow::SetExpanded(");
const setExpandedEnd = cpp.indexOf("void SearchWindow::TrimIdleMemory()", setExpandedStart);
const setExpandedBody = cpp.slice(setExpandedStart, setExpandedEnd);
assert.match(setExpandedBody, /PlaceBandChild\(rect\.left,\s*rect\.top,\s*kWindowWidth,\s*kCollapsedHeight\)/, "Band-mode capsule must stay at kCollapsedHeight");
assert.match(setExpandedBody, /HideResultsPopup\(\);/, "Collapsing must hide and release the results popup");
assert.match(setExpandedBody, /expanded_\s*\?\s*HWND_TOPMOST\s*:\s*HWND_NOTOPMOST/, "Fallback mode must temporarily lift while expanded and drop back on collapse");

// 5. No-activate click handling and ExecuteSelected(false)
const procStart = cpp.indexOf("LRESULT CALLBACK SearchWindow::ResultsPopupProc(");
const msgStart = cpp.indexOf("LRESULT SearchWindow::HandleResultsPopupMessage(");
const procBody = cpp.slice(procStart, msgStart);
assert.match(procBody, /if \(self\) self->resultsPopup_\.hwnd = hwnd;/, "ResultsPopupProc must bind resultsPopup_.hwnd during WM_NCCREATE");
const msgBody = cpp.slice(msgStart);
assert.match(msgBody, /HandleResultsPopupMessage\(HWND hwnd,/, "HandleResultsPopupMessage must take HWND hwnd so DefWindowProcW never receives nullptr during WM_NCCREATE");
assert.match(msgBody, /return DefWindowProcW\(hwnd, message, wParam, lParam\);/, "Default fallback must pass hwnd, not resultsPopup_.hwnd");
assert.doesNotMatch(msgBody, /DefWindowProcW\(resultsPopup_\.hwnd,/, "Must never call DefWindowProcW(resultsPopup_.hwnd, ...)");
assert.match(msgBody, /case WM_MOUSEACTIVATE:\s*return MA_NOACTIVATE;/, "Popup must never steal focus on click");
assert.match(msgBody, /ExecuteSelected\(false\);/, "Clicking a launchable/answer row must run ExecuteSelected(false)");

console.log("PASS search-results-popup-topmost");
