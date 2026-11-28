#!/usr/bin/env bash
# 校验"状态只有一份真相"。
#
# 为什么需要它:docs/CONTINUOUS_DEVELOPMENT_BOARD.md 自称唯一执行队列,但 2026-11-28 之前
# 它同时说了两套话 ——
#   · 头部写 `991d10f3` 是"最新代码提交",而 HEAD 早已前进（先是 `10b47c9a`，再是 `fddc39ea`）；
#   · §14 里"首批结论表"说 CAP-02/CAP-05 是 🟡，"权威状态表"说它们是 ⏳。
# 两张表都自称有据。**读的人无法从文档本身判断该信哪一张** —— 这不是排版问题,是让所有
# 依赖这张表的决策（先做哪个任务、哪些还能算完成）都站在一个可能是错的前提上。
#
# 状态表没有测试覆盖,所以它和代码一样会**静默腐烂**。这道门就是它的测试。
#
# 它查四件事:
#   1. 头部"最新代码提交"的 SHA 必须能解析、必须是 HEAD 的祖先,而且它到 HEAD 之间
#      **不得有改动产品代码的提交**（`src/`、`packaging/`、`.github/`、`CMakeLists.txt`）。
#      只改文档/脚本的提交允许落后 —— 否则这道门连它自己的提交都不允许（提交本身就会
#      移动 HEAD），规则会变成"每次改文档都得回头改自己刚写下的 SHA"，那不是真相,是仪式。
#      "代码核对基线 SHA"可以不等 HEAD（它就是基线），但必须能解析。
#   2. §14 两张表里同一个任务 ID 不能各写一个状态:首批结论表对队列任务只允许写
#      "见下表"这种镜像引用,写了状态符号即判红（一份状态写两处,迟早对不上）。
#   3. TODO §11 里每条证据记录写的"目标 SHA"必须能 `git rev-parse` 解析 ——
#      解析不了的 SHA 等于没有证据（读者按它查不到任何东西）。
#   4. 状态枚举只用 §2 定义的 7 种（✅🟡🟠⛔⬜⏳🔎）。新造一个符号等于新造一种语义,
#      而没有任何一处代码会读它。
#
# 额外一条一致性检查（顺带发现的第二真相源）:TODO §11 每条证据记录末尾写的"面板状态 X"
# 必须和权威表里同一 ID 的状态一致。TODO 自己写着"状态统一维护在面板",那么它复述的
# 那个状态就是一份副本,副本漂了要报出来。
#
# 边界（刻意不做的）:
#   · 不判断某个状态**对不对**。"WALL-03 该不该是 🟡"要读代码与证据,门的职责只是
#     保证"文档内部自洽 + 引用的提交真的存在"。改错状态它拦不住,改**一半**它拦得住。
#   · 不查除 §14 之外的历史叙述。§14 之后还有大量"再续 N"的记录,那些是**当时**的
#     事实,按定义会与今天不同,拿今天的 HEAD 去校验它们只会制造噪声。
#
# 反空洞:门只在"找到了该找的东西"时才可能通过。表少了一张、行数塌了、TODO 里一条
# 目标 SHA 都没找到 —— 都判红,而不是"没查到问题所以通过"。这道门的前身教训写在
# src/tests/ShippedPackageAssets.cpp 里:一道永远不失败的门,与一道好门在通过的那一刻
# 长得一模一样。
set -u

ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT" || exit 2

python3 - "$ROOT" <<'PY'
import re
import subprocess
import sys
import pathlib

root = pathlib.Path(sys.argv[1])
BOARD = root / "docs" / "CONTINUOUS_DEVELOPMENT_BOARD.md"
TODO = root / "docs" / "TODO.md"

ALLOWED = ["\u2705", "\U0001F7E1", "\U0001F7E0", "\u26D4", "\u2B1C", "\u23F3", "\U0001F50E"]
# ✅ 🟡 🟠 ⛔ ⬜ ⏳ 🔎
ALLOWED_NAMES = {"\u2705": "Done", "\U0001F7E1": "In progress", "\U0001F7E0": "Needs device",
                 "\u26D4": "Blocked", "\u2B1C": "Ready", "\u23F3": "Planned",
                 "\U0001F50E": "Verify"}

problems = []
notes = []


def resolve(sha):
    r = subprocess.run(["git", "rev-parse", "--verify", "--quiet", sha + "^{commit}"],
                       cwd=str(root), capture_output=True, text=True)
    return r.stdout.strip() if r.returncode == 0 else None


head = resolve("HEAD")
if not head:
    print("无法解析 HEAD —— 这不是文档问题,是仓库状态问题。")
    sys.exit(2)
head_short = head[:8]

board = BOARD.read_text(encoding="utf-8")
todo = TODO.read_text(encoding="utf-8")


# ---------------------------------------------------------------- 1. 头部 SHA
CODE_PATHS = ["src", "packaging", ".github", "CMakeLists.txt"]

m = re.search(r"\u6700\u65b0\u4ee3\u7801\u63d0\u4ea4\s*\**\s*`([0-9a-f]{7,40})`", board)
if not m:
    problems.append("看板头部找不到“最新代码提交 `<sha>`”。这一行是读者判断“表停在哪”的唯一入口,"
                    "删掉它就等于让文档无法自证时效。")
else:
    declared = m.group(1)
    got = resolve(declared)
    if not got:
        problems.append("看板头部“最新代码提交 `%s`”在仓库里解析不了。" % declared)
    elif got == head:
        notes.append("头部 SHA = HEAD = `%s`" % head_short)
    else:
        anc = subprocess.run(["git", "merge-base", "--is-ancestor", got, head],
                             cwd=str(root), capture_output=True)
        if anc.returncode != 0:
            problems.append("看板头部写着“最新代码提交 `%s`”,但它不是 HEAD（`%s`）的祖先 —— "
                            "这一行应该指一个真实走过的提交。" % (declared, head_short))
        else:
            r = subprocess.run(["git", "rev-list", "--oneline", got + "..HEAD", "--"] + CODE_PATHS,
                               cwd=str(root), capture_output=True, text=True)
            code_commits = [l for l in r.stdout.strip().split("\n") if l.strip()]
            if code_commits:
                problems.append("看板头部写着“最新代码提交 `%s`”,但它之后已有 %d 个改动产品代码的"
                                "提交（`src/`/`packaging/`/`.github/`/`CMakeLists.txt`）:\n%s\n"
                                "      表停在旧代码状态上,读者会按旧前提判断哪些任务还算完成。"
                                % (declared, len(code_commits),
                                   "\n".join("        " + c[:100] for c in code_commits[:5])))
            else:
                n = len(subprocess.run(["git", "rev-list", got + "..HEAD"], cwd=str(root),
                                       capture_output=True, text=True).stdout.strip().split("\n"))
                notes.append("头部 SHA `%s` 落后 HEAD `%s` %d 个提交,但落后部分只动文档/脚本"
                             "（允许）" % (declared, head_short, n))

m = re.search(r"\u4ee3\u7801\u6838\u5bf9\u57fa\u7ebf SHA\uff1a`([0-9a-f]{7,40})`", board)
if not m:
    problems.append("看板头部找不到“代码核对基线 SHA：`<sha>`”。基线可以不等 HEAD,但必须写明且可解析。")
else:
    base = m.group(1)
    if not resolve(base):
        problems.append("看板头部“代码核对基线 SHA `%s`”在仓库里解析不了。" % base)
    else:
        notes.append("基线 SHA `%s` 可解析（允许与 HEAD 不同）" % base[:8])


# ------------------------------------------------- 2. §14 两张表的结构与状态
lines = board.split("\n")
start = None
for i, line in enumerate(lines):
    if line.startswith("## 14."):
        start = i
        break
if start is None:
    print("❌ 找不到 `## 14.` 这一节 —— 门要查的东西不在了。")
    sys.exit(1)
end = len(lines)
for j in range(start + 1, len(lines)):
    if lines[j].startswith("## "):
        end = j
        break


def parse_table(i):
    """从表头行 i 起解析一张 markdown 表,返回 (rows, next_index)。

    rows 是去掉首尾空段后的单元格列表;分隔行（---）跳过。
    """
    rows = []
    j = i + 1
    while j < len(lines) and lines[j].lstrip().startswith("|"):
        cells = [c.strip() for c in lines[j].strip().strip("|").split("|")]
        if not all(re.fullmatch(r":?-{2,}:?", c) for c in cells):
            rows.append(cells)
        j += 1
    return rows, j


tables = []   # (header_cells, rows, line_no)
i = start
while i < end:
    if lines[i].lstrip().startswith("|"):
        header = [c.strip() for c in lines[i].strip().strip("|").split("|")]
        rows, nxt = parse_table(i)
        tables.append((header, rows, i + 1))
        i = nxt
    else:
        i += 1

first = None   # 首批结论表
auth = None    # 权威状态表
for header, rows, lineno in tables:
    joined = "|".join(header)
    if "\u7ed3\u8bba" in joined and "\u72b6\u6001" in joined:
        first = (header, rows, lineno)
    if "\u4f9d\u8d56" in joined and "\u9636\u6bb5" in joined and header[:2] == ["ID", "\u9636\u6bb5"]:
        auth = (header, rows, lineno)

MIRROR = re.compile(r"^(见|参见|镜像)")
QUEUE_ID = re.compile(r"^(PRO|CAP|WALL|WPRO|AIP|ADV)-\d+$")


def status_of(cell):
    """把状态单元格拆成 ('symbol', sym) / ('mirror', text) / ('bad', text)。"""
    text = cell.replace("**", "").strip()
    if MIRROR.match(text):
        return ("mirror", text)
    for sym in ALLOWED:
        if text.startswith(sym):
            return ("symbol", sym)
    return ("bad", text)


auth_status = {}
if not auth:
    problems.append("§14 找不到权威状态表（表头应含 `ID | 阶段 | 状态 | 任务 | 依赖`）。"
                    "两张表少一张,这道门就查不到任何冲突 —— 而它仍会打印通过。")
else:
    header, rows, lineno = auth
    if len(rows) < 30:
        problems.append("§14 权威状态表只有 %d 行(第 %d 行起)。它记着 36 个专业版任务,"
                        "行数塌了说明表被截断或搬家了。" % (len(rows), lineno))
    for cells in rows:
        if len(cells) < 3:
            problems.append("§14 权威状态表第 %d 行起有一行不足 3 列:%s" % (lineno, cells))
            continue
        tid, st = cells[0].strip(), cells[2].strip()
        kind, val = status_of(st)
        if kind == "bad":
            problems.append("§14 权威状态表 %s 的状态 `%s` 不在 §2 定义的 7 种枚举里"
                            "（%s）。" % (tid, st[:20], " ".join(ALLOWED)))
            continue
        if kind == "mirror":
            problems.append("§14 权威状态表 %s 写成了镜像引用 `%s` —— 它是唯一状态源,"
                            "不能指向别处。" % (tid, st[:20]))
            continue
        auth_status[tid] = val
    notes.append("权威状态表 %d 行,状态枚举全部合法" % len(rows))

if not first:
    problems.append("§14 找不到首批结论表（表头应含 `项 | 状态 | 结论`）。")
else:
    header, rows, lineno = first
    if len(rows) < 5:
        problems.append("§14 首批结论表只有 %d 行(第 %d 行起),行数塌了。" % (len(rows), lineno))
    mirrored = 0
    for cells in rows:
        if len(cells) < 2:
            problems.append("§14 首批结论表第 %d 行起有一行不足 2 列:%s" % (lineno, cells))
            continue
        tid, st = cells[0].strip(), cells[1].strip()
        kind, val = status_of(st)
        if kind == "mirror":
            mirrored += 1
            if QUEUE_ID.match(tid) and auth and tid not in auth_status:
                problems.append("§14 首批结论表 %s 写“%s”,但权威表里没有 %s 这一行 —— "
                                "这个任务的状态无处可查。" % (tid, st[:12], tid))
            continue
        if kind == "bad":
            problems.append("§14 首批结论表 %s 的状态 `%s` 不在 §2 的 7 种枚举里,也不是"
                            "镜像引用（以“见”开头）。" % (tid, st[:20]))
            continue
        # 写了状态符号:只允许是权威表里没有的项(D-* 缺陷),队列任务一律判红。
        if QUEUE_ID.match(tid):
            problems.append("§14 首批结论表给队列任务 %s 写了状态 %s（权威表是 %s）。\n"
                            "      同一件事写两处就是两份真相,值相同也是重复;队列任务的状态只在"
                            "权威表维护,此处应写“见下表”。" % (tid, val, auth_status.get(tid, "缺失")))
    notes.append("首批结论表 %d 行,其中 %d 行是镜像引用" % (len(rows), mirrored))


# ----------------------------------------------------------- 3. TODO 证据 SHA
sha_spans = list(re.finditer(r"\u76ee\u6807\s*SHA\s*=\s*`([0-9a-f]{7,40})`", todo))
if not sha_spans:
    problems.append("TODO 里一条“目标 SHA=`<sha>`”都没找到。证据记录的核心就是那个 SHA,"
                    "全没了说明格式变了而门还在按旧格式查。")
for m in sha_spans:
    sha = m.group(1)
    if not resolve(sha):
        ctx = todo[max(0, m.start() - 60):m.start()].replace("\n", " ")[-50:]
        problems.append("TODO 证据记录的“目标 SHA `%s`”解析不了（上下文：…%s）。"
                        "读者按它查不到任何提交,等于没有证据。" % (sha, ctx))
if sha_spans:
    notes.append("TODO 证据目标 SHA %d 处,全部可解析" % len(sha_spans))


# ----------------------------------- 4. TODO 的“面板状态”副本 vs 权威表
sec = todo.find("## 11.")
if sec < 0:
    problems.append("TODO 里找不到 `## 11.` 专业版任务一节。")
else:
    cur = None
    checked_copies = 0
    for line in todo[sec:].split("\n"):
        m = re.match(r"^### ([A-Z]+-\d+)", line)
        if m:
            cur = m.group(1)
        if cur and "\u9762\u677f\u72b6\u6001" in line:
            tail = line[line.index("\u9762\u677f\u72b6\u6001"):]
            sym = next((s for s in ALLOWED if s in tail), None)
            if not sym:
                continue
            checked_copies += 1
            if auth_status and cur in auth_status and auth_status[cur] != sym:
                problems.append("TODO §11 %s 写“面板状态 %s”,权威表是 %s。"
                                "TODO 自己声明状态统一维护在面板,它复述的这份副本漂了。"
                                % (cur, sym, auth_status[cur]))
        if line.startswith("## ") and not line.startswith("## 11."):
            break
    if checked_copies == 0:
        problems.append("TODO §11 里一条“面板状态 X”都没解析出来 —— 这道交叉检查成了空转。")
    else:
        notes.append("TODO §11 面板状态副本 %d 条,与权威表逐条比对" % checked_copies)


# ------------------------------------------------------------------- 结论
print("看板 / TODO 状态一致性: %d 项检查" % len(notes))
for n in notes:
    print("  · %s" % n)

if problems:
    print()
    print("❌ %d 处状态真相不一致:" % len(problems))
    for p in problems:
        print("      · %s" % p)
    print()
    print("  状态表没有测试覆盖,所以它和代码一样会静默腐烂。")
    print("  一张停在旧 HEAD 上的队列表,会让接下来的每个决定都站在错的前提上。")
    sys.exit(1)

print()
print("✅ 头部 SHA 与 HEAD 同步或只落后于文档/脚本提交；两张表只有一份状态；证据 SHA 全部可解析；枚举合法")
sys.exit(0)
PY
