# -*- coding: utf-8 -*-
"""验收：中文节点图是否覆盖源 CFG 的全部块与全部节点。

用法：
  python tools/alas2maa/check_cfg_zh.py <zh.json>        # 单个
  python tools/alas2maa/check_cfg_zh.py --all            # 全量（缺文件即 FAIL）
退出码：0 全 OK，1 有 FAIL。
"""
import argparse
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CFG = ROOT / "tools" / "alas2maa" / "out" / "cfg"
ZH = ROOT / "tools" / "alas2maa" / "out" / "cfg_zh"

CJK = re.compile(r"[\u4e00-\u9fff]")


def check_one(path):
    """返回 (task, problems[])。"""
    problems = []
    try:
        zh = json.loads(Path(path).read_text(encoding="utf-8"))
    except (OSError, ValueError) as exc:
        return Path(path).stem, ["读不了或不是合法 JSON：%s" % exc]

    task = zh.get("task") or Path(path).stem
    src_path = CFG / (Path(path).name)
    if not src_path.is_file():
        if task.startswith("TASK_"):
            src_path = CFG / ("%s.json" % task)
    if not src_path.is_file():
        return task, ["找不到源 CFG：%s" % src_path]
    src = json.loads(src_path.read_text(encoding="utf-8"))

    if not zh.get("summary") or not CJK.search(str(zh.get("summary"))):
        problems.append("summary 缺失或不是中文")

    src_blocks = src.get("blocks") or {}
    out_blocks = zh.get("blocks") or {}
    missing = sorted(set(src_blocks) - set(out_blocks))
    extra = sorted(set(out_blocks) - set(src_blocks))
    if missing:
        problems.append("缺块 %s" % ", ".join(missing[:6]))
    if extra:
        problems.append("多出块 %s" % ", ".join(extra[:6]))

    for bid, sb in src_blocks.items():
        ob = out_blocks.get(bid)
        if not isinstance(ob, dict):
            continue
        if not ob.get("zh") or not CJK.search(str(ob.get("zh"))):
            problems.append("%s 的 zh 缺失或不是中文" % bid)
        src_nodes = sb.get("do") or []
        out_nodes = ob.get("nodes") or {}
        miss = [n for n in src_nodes if n not in out_nodes]
        if miss:
            problems.append("%s 缺节点中文名：%s" % (bid, ", ".join(miss[:4])))
        bad = [n for n in src_nodes if n in out_nodes
               and not CJK.search(str(out_nodes[n]))]
        if bad:
            problems.append("%s 节点名不是中文：%s" % (bid, ", ".join(bad[:4])))
    return task, problems


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("files", nargs="*")
    ap.add_argument("--all", action="store_true")
    ns = ap.parse_args()

    targets = []
    if ns.all:
        for f in sorted(CFG.glob("*.json")):
            targets.append(ZH / f.name)
    else:
        targets = [Path(f) for f in ns.files]

    if not targets:
        print("用法：check_cfg_zh.py <file> | --all")
        return 2

    failed = 0
    for t in targets:
        if not Path(t).is_file():
            print("FAIL  %-26s 缺文件：%s" % (Path(t).stem, t))
            failed += 1
            continue
        task, problems = check_one(t)
        if problems:
            failed += 1
            print("FAIL  %-26s %s" % (task, " | ".join(problems[:4])))
        else:
            src = CFG / ("%s.json" % task)
            blocks = len((json.loads(src.read_text(encoding="utf-8")).get("blocks") or {}))
            print("OK    %-26s blocks=%d" % (task, blocks))

    total = len(targets)
    print("check_cfg_zh: %d/%d OK" % (total - failed, total))
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
