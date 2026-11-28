"""校验 AGENTS.md「结构基线」与 docs/结构图.html 是否同步。

规则：
  - `docs/AGENTS.md` 里有一行 `**节点清单（N）**：A · B · C ...`
  - `docs/结构图.html` 里每个节点写成 `<g class="node ...">`
  - 两边的节点数必须相等，且 HTML 里节点数落在 8..15

退出码：0 = 同步；1 = 不一致或节点数越界；2 = 输入缺失。

用法：python tools/check_structure_md.py
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
AGENTS = ROOT / "docs" / "AGENTS.md"
HTML = ROOT / "docs" / "结构图.html"
MIN_NODES, MAX_NODES = 8, 15


def parse_agents(path):
    if not path.is_file():
        print("FAIL 缺少 %s" % path)
        return None
    text = path.read_text(encoding="utf-8", errors="replace")
    match = re.search(r"\*\*节点清单（(\d+)）\*\*：(.*)", text)
    if not match:
        print("FAIL AGENTS.md 没有「节点清单（N）」这一行")
        return None
    declared = int(match.group(1))
    names = [item.strip() for item in re.split(r"[·、]", match.group(2)) if item.strip()]
    return declared, names


def count_html(path):
    if not path.is_file():
        print("FAIL 缺少 %s" % path)
        return None
    text = path.read_text(encoding="utf-8", errors="replace")
    return len(re.findall(r'<g class="node\b', text))


def main():
    parsed = parse_agents(AGENTS)
    if parsed is None:
        return 2
    declared, names = parsed
    html_nodes = count_html(HTML)
    if html_nodes is None:
        return 2

    print("AGENTS.md 声明 = %d，实际列出 = %d" % (declared, len(names)))
    print("结构图.html 节点 = %d" % html_nodes)

    ok = True
    if declared != len(names):
        print("FAIL 声明 %d 与清单条数 %d 不一致" % (declared, len(names)))
        ok = False
    if html_nodes != declared:
        print("FAIL 图里有 %d 个节点，AGENTS.md 声明 %d 个" % (html_nodes, declared))
        ok = False
    if not (MIN_NODES <= html_nodes <= MAX_NODES):
        print("FAIL 节点数 %d 不在 %d..%d" % (html_nodes, MIN_NODES, MAX_NODES))
        ok = False

    print("%s n=%d" % ("PASS" if ok else "FAIL", html_nodes))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
